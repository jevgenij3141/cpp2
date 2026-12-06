#!/usr/bin/env bash
set -euo pipefail

if [[ ${1:-} == --help ]]; then
    printf 'Usage: %s [path/to/classic-cpp]\n' "${0##*/}"
    exit 0
fi
if (( $# > 1 )); then
    printf 'Usage: %s [path/to/classic-cpp]\n' "${0##*/}" >&2
    exit 2
fi

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
ide=${1:-"$repo/build/classic-cpp"}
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
    cat <<'LAUNCHER'
if [[ ! -x $ide ]]; then
    printf 'IDE executable not found: %s\nRun install-cpp2.sh again with its new path.\n' "$ide" >&2
    exit 1
fi
if (( $# == 0 )); then
    set -- .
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
