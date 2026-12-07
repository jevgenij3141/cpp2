#!/usr/bin/env bash
set -euo pipefail

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
binary=${1:-"$repo/build/classic-cpp"}
bundle=${2:-"$repo/build/wsl"}
mkdir -p -- "$bundle/bin" "$bundle/lib" "$bundle/share" "$bundle/lib/pixbuf"
install -m 755 -- "$binary" "$bundle/bin/classic-cpp"

gtk_lib=$(pkg-config --variable=libdir gtk4)
pixbuf="$gtk_lib/gdk-pixbuf-2.0"
install -m 755 -- "$pixbuf/gdk-pixbuf-query-loaders" "$bundle/bin/"
for plugin in "$pixbuf"/2.10.0/loaders/*.so; do
    install -m 755 -- "$plugin" "$bundle/lib/pixbuf/"
done

declare -A copied=()
for executable in "$binary" "$bundle/bin/gdk-pixbuf-query-loaders" "$bundle"/lib/pixbuf/*.so; do
    dependencies=$(LC_ALL=C ldd "$executable")
    if [[ $dependencies == *'not found'* ]]; then
        printf 'Unresolved libraries for %s\n%s\n' "$executable" "$dependencies" >&2
        exit 1
    fi
    while IFS= read -r library; do
        if [[ ! -v copied["$library"] ]]; then
            cp -L -- "$library" "$bundle/lib/"
            copied["$library"]=1
        fi
    done < <(awk '($2 == "=>" && $3 ~ /^\//) {print $3} ($1 ~ /^\//) {print $1}' <<<"$dependencies")
done
# The bundle targets x86-64 WSL. Keep the loader from the same libc as the libraries.
install -m 755 -- /lib64/ld-linux-x86-64.so.2 "$bundle/lib/ld-linux-x86-64.so.2"
cp -a -- /usr/share/gtksourceview-5 /usr/share/icons /usr/share/glib-2.0 "$bundle/share/"
install -m 755 -- "$repo/wsl/launch" "$bundle/launch"
printf 'WSL bundle ready: %s\n' "$bundle"
