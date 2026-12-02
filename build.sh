#!/usr/bin/env bash
set -euo pipefail

export ONYX_PATH="${ONYX_PATH:-$HOME/.onyx}"
export PATH="$ONYX_PATH/bin:$PATH"

CMD="${1:-all}"

build_native() {
    mkdir -p bin
    echo "Building native libonyx bridge -> bin/odit_wasm_host.so"
    gcc -O2 -fPIC -shared -Wall -Wno-missing-braces -Wno-unused-parameter \
        -I"$ONYX_PATH/include" \
        native/wasm_host.c native/terminal.c -o bin/odit_wasm_host.so \
        -ldl
    # Onyx loads .dylib on Darwin. The bridge is the same Mach-O either way.
    if [[ "$(uname)" == Darwin ]]; then
        cp -f bin/odit_wasm_host.so bin/odit_wasm_host.dylib
    fi
    if [[ -f "$ONYX_PATH/lib/odit_wasm_host.so" ]]; then
        cp -f bin/odit_wasm_host.so "$ONYX_PATH/lib/odit_wasm_host.so"
    fi
    if [[ -f "$ONYX_PATH/lib/odit_wasm_host.dylib" ]]; then
        cp -f bin/odit_wasm_host.dylib "$ONYX_PATH/lib/odit_wasm_host.dylib"
    fi
}

build_plugins() {
    mkdir -p build/plugins
    for dir in plugins/*/; do
        if [[ -f "${dir}main.onyx" ]]; then
            local name
            name="$(basename "$dir")"
            echo "Building WASM plugin ${name} -> build/plugins/${name}.wasm"
            onyx build -r js --wasm-mvp \
                -o "build/plugins/${name}.wasm" "${dir}main.onyx"
            rm -f "build/plugins/${name}.wasm.js"
        fi
    done
}

build_host() {
    mkdir -p build
    if [[ ! -f "bin/onyx_raylib.so" ]]; then
        onyx sync
    fi
    echo "Building odit host -> build/odit.wasm"
    onyx build -o build/odit.wasm src/main.onyx
    onyx build-exe -o build/odit src/main.onyx
}

case "$CMD" in
    native)      build_native ;;
    plugins)     build_plugins ;;
    host)        build_host ;;
    sync-raylib) sync_raylib ;;
    all)
        build_native
        build_plugins
        build_host
        echo "Build complete!"
        ;;
    unit)
        onyx run tests/odit_test.onyx -- --verbose
        ;;
    test)
        build_native
        build_plugins
        build_host
        onyx run tests/odit_test.onyx -- --verbose
        onyx run src/main.onyx -- --self-test
        ;;
    run)
        build_native
        build_plugins
        build_host
        shift || true
        onyx run src/main.onyx -- "${1:-src/main.onyx}"
        ;;
    install)
        build_native
        build_plugins
        build_host
        ODIT_HOME="${ODIT_HOME:-$HOME/.local/share/odit}"
        BIN_DIR="$HOME/.local/bin"
        mkdir -p "$ONYX_PATH/lib" "$ODIT_HOME/plugins" "$BIN_DIR"
        cp -f bin/odit_wasm_host.dylib bin/onyx_raylib.dylib "$ONYX_PATH/lib/"
        cp -f build/odit.wasm "$ODIT_HOME/odit.wasm"
        cp -f build/odit "$ODIT_HOME/odit"
        cp -f build/plugins/*.wasm "$ODIT_HOME/plugins/"
        cat > "$BIN_DIR/odit" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
export ONYX_PATH="${ONYX_PATH:-$HOME/.onyx}"
export ODIT_HOME="${ODIT_HOME:-$HOME/.local/share/odit}"
export DYLD_LIBRARY_PATH="${ONYX_PATH:-$HOME/.onyx}/lib"
# exec "$ONYX_PATH/bin/onyx" run --jit "$ODIT_HOME/odit.wasm" -- "$@"
exec "$ODIT_HOME/odit" "$@"
EOF
        chmod +x "$BIN_DIR/odit"
        echo "Installed! Run 'odit' from any project directory (ensure $BIN_DIR is on PATH)."
        ;;
    clean)
        rm -rf build bin/odit_wasm_host.so
        ;;
    *)
        echo "Usage: $0 {all|native|plugins|host|sync-raylib|run [file]|test|install|clean}"
        exit 1
        ;;
esac
