#!/usr/bin/env python3
"""The translations: turned into C at build time, and checked by a test.

  po.py c OUTPUT.c LANGUAGE.po...     a table for each language
  po.py check SOURCE_ROOT             every marked text has its translation

Nothing is read when the program runs, and nothing else is needed to build
it: the .po files are the usual ones, for any editor of translations.
"""
import glob
import os
import re
import sys

LITERAL = r'"((?:[^"\\\n]|\\.)*)"'
SEQUENCE = LITERAL + r'(?:\s*' + LITERAL + r')*'
FORMAT = re.compile(r'%[-+ #0]*[0-9]*(?:\.[0-9]+)?(?:hh|h|ll|l|z)?[a-zA-Z]')


def joined(text):
    return ''.join(re.findall(LITERAL, text))


def read_po(path):
    """The entries, texts still written as in C: {original: translation}."""
    entries, key, value, where = {}, None, None, None
    with open(path, encoding='utf-8') as source:
        lines = source.read().splitlines()
    for line in lines + ['msgid ""']:
        if line.startswith('msgid '):
            if key:
                if key in entries:
                    sys.exit('%s: twice: "%s"' % (path, key))
                entries[key] = value
            key, value, where = joined(line), '', 'id'
        elif line.startswith('msgstr '):
            value, where = joined(line), 'str'
        elif line.startswith('"'):
            if where == 'id':
                key += joined(line)
            else:
                value += joined(line)
    return entries


def wrong(original, translated):
    """What makes a translation dangerous, or plainly forgotten."""
    if not translated:
        return 'not translated'
    if FORMAT.findall(original.replace('%%', '')) != \
       FORMAT.findall(translated.replace('%%', '')):
        return 'other values in it, or in another order'
    for blank in (' ', '\\n', '…'):
        if original.startswith(blank) != translated.startswith(blank) or \
           original.endswith(blank) != translated.endswith(blank):
            return 'it begins or ends in another way'
    if original.count('_') == 1 and translated.count('_') != 1:
        return 'no letter underlined'
    return None


def marked(root):
    """The texts marked in the sources: {text: file}."""
    found = {}
    for path in sorted(glob.glob(os.path.join(root, 'src', '*.c')) +
                       glob.glob(os.path.join(root, 'tui', '*.c')) +
                       glob.glob(os.path.join(root, 'plugins', '*', '*.c'))):
        with open(path, encoding='utf-8') as source:
            text = source.read()
        for match in re.finditer(r'\bN?_ ?\(\s*(' + SEQUENCE + r')\s*\)', text):
            found[joined(match.group(1))] = os.path.relpath(path, root)
    return found


def check(root):
    problems = 0
    texts = marked(root)
    if len(texts) < 100:
        sys.exit('only %d texts found: wrong folder?' % len(texts))
    for path in sorted(glob.glob(os.path.join(root, 'po', '*.po'))):
        entries = read_po(path)
        name = os.path.basename(path)
        for text in texts:
            if text not in entries:
                print('%s: missing: "%s" (%s)' % (name, text, texts[text]))
                problems += 1
        for text, translated in entries.items():
            reason = wrong(text, translated)
            if text not in texts:
                reason = 'no longer in the sources'
            if reason:
                print('%s: %s: "%s"' % (name, reason, text))
                problems += 1
        print('%s: %d texts' % (name, len(entries)))
    sys.exit(1 if problems else 0)


def write_c(output, paths):
    with open(output, 'w', encoding='utf-8', newline='\n') as out:
        out.write('/* Made by po.py from the .po files: not to be edited. */\n'
                  '#include "i18n.h"\n')
        names = []
        for path in paths:
            name = os.path.splitext(os.path.basename(path))[0]
            names.append(name)
            out.write('\nstatic const McText %s[] = {\n' % name)
            for text, translated in read_po(path).items():
                reason = wrong(text, translated)
                if reason:
                    sys.exit('%s: %s: "%s"' % (path, reason, text))
                out.write('  { "%s",\n    "%s" },\n' % (text, translated))
            out.write('  { NULL, NULL }\n};\n')
        out.write('\nconst McCatalogue mc_catalogues[] = {\n')
        for name in names:
            out.write('  { "%s", %s },\n' % (name, name))
        out.write('  { NULL, NULL }\n};\n')


if __name__ == '__main__':
    if len(sys.argv) > 3 and sys.argv[1] == 'c':
        write_c(sys.argv[2], sys.argv[3:])
    elif len(sys.argv) == 3 and sys.argv[1] == 'check':
        check(sys.argv[2])
    else:
        sys.exit(__doc__)
