"""The documents are held to rules as the code is: each is one of five and within its limit of words, and what they and the comments name exists."""
import re
import runpy
import subprocess
import unittest
from collections.abc import Iterator
from pathlib import Path
from typing import cast

REPO = Path(__file__).resolve().parent.parent.parent
WORDS = {'README.md': 450, 'SETUP.md': 550, 'DEVELOPMENT.md': 1000, 'PLAN.md': 600, 'CREDITS.md': 550}   # a new document needs a kind of its own
COMMANDS = {'ios/run.sh': 'ios/tools/app.py', 'android/run.sh': 'android/run.sh'}   # where each script lists its commands
MADE_UP = ('tools/tests/t_audit_public.py', 'tools/tests/t_docs.py')   # their paths are examples


def git(*arguments: str) -> list[str]:
    return subprocess.run(['git', '-C', str(REPO), *arguments], capture_output=True, text=True, check=False).stdout.splitlines()


TRACKED = [name for name in git('ls-files', '-co', '--exclude-standard') if (REPO / name).is_file() and not name.startswith('third_party/')]
FOLDERS = '|'.join(sorted({re.escape(name.split('/')[0]) for name in TRACKED if '/' in name and name[0] != '.'}))
PATH = re.compile(rf'(?<![\w./$~<>-])((?:{FOLDERS})/[\w./-]*\w)(?![\w{{}}*<]|/?\.\.\.|/[{{*<])')
DOCUMENTS = {name: (REPO / name).read_text() for name in WORDS}
CODE = {name: (REPO / name).read_bytes().decode(errors='ignore') for name in TRACKED if not name.endswith('.md')}
ALL_CODE = '\n'.join(CODE.values())
SHADER_CHAIN = {f'gfx/{name}' for name in cast(list[str], runpy.run_path(str(REPO / 'gfx/tools/dmsh_chain.py'))['FILES'])}   # plan item 328


def anchors(document: str) -> set[str]:
    """The names GitHub gives a document's headings"""
    return {re.sub(r'[^\w\- ]', '', title.lower()).replace(' ', '-') for title in re.findall(r'^#+ (.+)$', document, re.M)}


def missing(name: str, text: str) -> Iterator[str]:
    """The files a text names that neither exist, seen from any folder above the text, nor are made by a build (git ignores those)"""
    for path in sorted(set(PATH.findall(text))):
        if not any((REPO / folder / path).exists() for folder in Path(name).parents) and not git('check-ignore', path):
            yield f'{name}: {path}'


class Documents(unittest.TestCase):
    def test_kinds_and_words(self) -> None:
        self.assertEqual({name for name in git('ls-files', '-co', '--exclude-standard', '*.md') if (REPO / name).is_file()}, set(WORDS))
        self.assertEqual([name for name, text in DOCUMENTS.items() if len(text.split()) > WORDS[name]], [])

    def test_links(self) -> None:
        for name, text in DOCUMENTS.items():
            for target in re.findall(r'\]\((?!https?:)([^)]+)\)', text):
                path, _, anchor = target.partition('#')
                self.assertTrue((REPO / (path or name)).exists(), f'{name}: {target}')
                self.assertTrue(not anchor or anchor in anchors(DOCUMENTS[path or name]), f'{name}: {target}')

    def test_files(self) -> None:
        texts = DOCUMENTS | {name: text for name, text in CODE.items() if name not in SHADER_CHAIN and name not in MADE_UP}
        self.assertEqual([found for name, text in texts.items() for found in missing(name, text)], [])

    def test_settings(self) -> None:
        known = set(re.findall(r'\bDM_\w+', ALL_CODE))
        self.assertEqual({setting for text in DOCUMENTS.values() for setting in re.findall(r'\bDM_\w+', text)} - known, set())

    def test_commands(self) -> None:
        for script, listed in COMMANDS.items():
            known = set(re.findall(r'^(?:#   |  )([a-z][a-z-]*)\b', CODE[listed], re.M))
            used = {word for text in DOCUMENTS.values() for word in re.findall(rf'{script} ([a-z-]+)', text)}
            self.assertEqual(used - known, set(), script)

    def test_plan_items(self) -> None:
        cited = {item for match in re.findall(r'plan items? ((?:\d+[a-z]?(?: / | and |, )?)+)', ALL_CODE) for item in re.findall(r'\d+[a-z]?', match)}
        entries = re.findall(r'^- ((?:\d+[a-z]?(?:, )?)+) · (batch)?', DOCUMENTS['PLAN.md'], re.M)
        opened, recorded = ({item for items, batch in entries if bool(batch) == past for item in items.split(', ')} for past in (False, True))
        self.assertEqual(cited - opened - recorded, set(), 'cited, not in PLAN.md')
        self.assertEqual(recorded - cited, set(), 'recorded, cited nowhere')


if __name__ == '__main__':
    unittest.main()
