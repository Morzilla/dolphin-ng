#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# The texts of Dolphin NG to translate: read from the source into ng/translations/dolphin-ng.pot, and every
# po/<language>/dolphin-ng.po brought up to date with them (what was translated is kept).
#   update.sh            after changing texts in the code
#   update.sh ru         the same, and starts the Russian file if there is none
#   update.sh --check    changes nothing: tells how much of each language is translated, and checks the files
set -euo pipefail
NAME=dolphin-ng
SOURCES=(src)
KEYWORDS=(-kngTr:1 -kngTrc:1c,2 -kngTrn:2,3 -kplural:2,3 -kNG_TEXT:1 -kNG_TEXTS:1,2)
cd "$(dirname "$0")/../.."
POT=ng/translations/$NAME.pot
if [ "${1:-}" != --check ]; then
    new=$(mktemp)
    find "${SOURCES[@]}" \( -name '*.cpp' -o -name '*.h' \) | LC_ALL=C sort \
        | xgettext --files-from=- --from-code=UTF-8 --language=C++ --qt -k "${KEYWORDS[@]}" --add-comments=TRANSLATORS --no-wrap \
            --package-name="$NAME" --msgid-bugs-address="https://github.com/Morzilla/$NAME/issues" --output="$new"
    # (a new date alone is no change)
    if ! [ -f "$POT" ] || ! diff -q <(grep -v '^"POT-Creation-Date' "$POT") <(grep -v '^"POT-Creation-Date' "$new") >/dev/null; then
        cp "$new" "$POT"
    fi
    rm -f "$new"
    if [ -n "${1:-}" ] && ! [ -f "po/$1/$NAME.po" ]; then
        mkdir -p "po/$1"
        msginit --no-translator --no-wrap --locale="$1.UTF-8" --input="$POT" --output-file="po/$1/$NAME.po" 2>/dev/null
        echo "started po/$1/$NAME.po"
    fi
fi
for po in po/*/"$NAME.po"; do
    [ -f "$po" ] || continue
    [ "${1:-}" = --check ] || msgmerge --quiet --update --backup=none --no-wrap --no-fuzzy-matching "$po" "$POT"
    printf '%s: ' "$po"
    LC_ALL=C msgfmt --check --statistics --output-file=/dev/null "$po" 2>&1
done
