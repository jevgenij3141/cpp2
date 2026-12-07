#!/usr/bin/env bash
set -euo pipefail

usage() {
    printf 'Usage: %s [path/to/classic-cpp]\n       %s --windows [path/to/Visual CPP2.exe]\n' "${0##*/}" "${0##*/}"
}

if [[ ${1:-} == --help ]]; then
    usage
    exit 0
fi

mode=linux
if [[ ${1:-} == --windows ]]; then
    mode=windows
    shift
fi
if (( $# > 1 )); then
    usage >&2
    exit 2
fi

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
if [[ $mode == windows ]]; then
    if ! command -v wslpath >/dev/null; then
        printf 'Run the Windows launcher installer inside WSL.\n' >&2
        exit 1
    fi
    ide=${1:-"$repo/build/visual-cpp2-windows-x64/bin/Visual CPP2.exe"}
else
    ide=${1:-"$repo/build/classic-cpp"}
fi
if [[ ! -f $ide || ! -x $ide ]]; then
    printf 'IDE executable not found: %s\nBuild the IDE or pass its executable path.\n' "$ide" >&2
    exit 1
fi
ide=$(realpath -- "$ide")

bin=${CPP2_INSTALL_DIR:-"$HOME/.local/bin"}
launcher="$bin/cpp2"
marker='# Managed by Classic C++ install-cpp2.sh'
mkdir -p -- "$bin"
if [[ -L $launcher ]] || {
    [[ -e $launcher ]] && { [[ ! -f $launcher ]] || ! grep -Fxq -- "$marker" "$launcher"; }
}; then
    printf 'Existing command left untouched: %s\n' "$launcher" >&2
    exit 1
fi

temporary=$(mktemp -- "$bin/.cpp2.XXXXXXXX")
trap 'rm -f -- "$temporary"' EXIT
{
    printf '#!/usr/bin/env bash\n%s\n' "$marker"
    printf 'ide=%q\n' "$ide"
    printf 'mode=%q\n' "$mode"
    cat <<'LAUNCHER'
if [[ ! -x $ide ]]; then
    printf 'IDE executable not found: %s\nRun install-cpp2.sh again with its new path.\n' "$ide" >&2
    exit 1
fi
if (( $# == 0 )); then
    set -- .
fi
if [[ $mode == windows ]]; then
    arguments=()
    for argument; do
        case $argument in
            --help|--help-*) arguments+=("$argument"); continue ;;
        esac
        if ! absolute=$(realpath -e -- "$argument") ||
           ! windows_path=$(wslpath -w "$absolute"); then
            printf 'Could not open this path from WSL: %s\n' "$argument" >&2
            exit 1
        fi
        arguments+=("$windows_path")
    done
    if [[ -n ${WSL_DISTRO_NAME:-} ]]; then
        export VISUAL_CPP2_WSL_DISTRO=$WSL_DISTRO_NAME
        export WSLENV="${WSLENV:+$WSLENV:}VISUAL_CPP2_WSL_DISTRO/w"
    fi
    exec "$ide" "${arguments[@]}"
fi
exec "$ide" "$@"
LAUNCHER
} >"$temporary"
chmod 755 -- "$temporary"
mv -Tf -- "$temporary" "$launcher"

printf 'Installed %s\n' "$launcher"
if [[ -n ${CPP2_INSTALL_DIR:-} ]]; then
    exit 0
fi
case ":$PATH:" in
    *":$bin:"*) ;;
    *)
        login_shell=${SHELL:-}
        case ${login_shell##*/} in
            bash) profile="$HOME/.bashrc" ;;
            zsh) profile="${ZDOTDIR:-$HOME}/.zshrc" ;;
            *) profile= ;;
        esac
        if [[ -n $profile ]]; then
            path_line='case ":$PATH:" in *":$HOME/.local/bin:"*) ;; *) export PATH="$HOME/.local/bin:$PATH" ;; esac'
            if ! grep -Fxq -- "$path_line" "$profile" 2>/dev/null; then
                printf '\n%s\n' "$path_line" >>"$profile"
            fi
            printf 'Open a new terminal or run: source %q\n' "$profile"
        else
            printf 'Add %s to PATH in your shell settings.\n' "$bin"
        fi
        ;;
esac
