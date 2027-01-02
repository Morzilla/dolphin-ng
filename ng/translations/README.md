# Translating Dolphin NG

English is the fallback. Each translation, including Italian, lives in its own file:

    po/<language>/dolphin-ng.po        for example po/ru/dolphin-ng.po, po/pt_BR/dolphin-ng.po

It holds the texts that Dolphin NG adds. The rest of the interface comes from KDE's Dolphin and is translated by KDE (`po/<language>/dolphin.po`): please don't change it here.

## With a program

Open the file with [Lokalize](https://apps.kde.org/lokalize/) or [Poedit](https://poedit.net/), translate what you
like and send it as a pull request, or attach it to an issue. It does not have to be complete: what is missing stays
in English.

If your language has no file yet, take [dolphin-ng.pot](dolphin-ng.pot) as the template (Poedit: *New from POT file*), or run

    ng/translations/update.sh ru

## A few things to know

- `%1`, `%2` are filled in by the program: keep them, in any order.
- Texts with a number have a form for each plural of your language. Write `%1` in all of them.
- A line `msgctxt` tells what the text is about, where the same English word may need two translations.
- Use `ngTr("English")` in the source, `ngTrc("context", "English")` to distinguish meanings, and
  `ngTrn(count, "one", "many")` for plurals.
- The names *Breeze NG*, *Dolphin NG*, *Aurora*, *Glass* and *Soft* stay as they are.

## Trying it without building

    mkdir -p ~/ng-locale/ru/LC_MESSAGES
    msgfmt po/ru/dolphin-ng.po -o ~/ng-locale/ru/LC_MESSAGES/dolphin-ng.mo
    LANGUAGE=ru LC_ALL=ru_RU.UTF-8 NG_LOCALEDIR=~/ng-locale dolphin-ng

## After changing texts in the code

    ng/translations/update.sh            brings the template and every language up to date
    ng/translations/update.sh --check    how much of each language is translated
