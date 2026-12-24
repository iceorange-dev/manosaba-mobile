"""tools/audit_public.py: what it refuses by path and by content, a key that was committed and deleted, and this repository itself."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO / 'tools'))

import audit_public
from audit_public import Repository

KEY = 'ab' * 32   # made up


class Audit(unittest.TestCase):
    def test_paths(self) -> None:
        for path in ('prod.keys', 'keys/notes.txt', 'work/a.txt', 'a/RomFS/b', 'game/main.nso', '.env', 'sd_backup_1', 'x/icon.PNG'):
            self.assertIsNotNone(audit_public.path_problem(path), path)
        for path in ('ios/local.env.example', 'src/keys.c', 'tools/work.py'):
            self.assertIsNone(audit_public.path_problem(path), path)

    def test_contents(self) -> None:
        lines = (f'// pasted\nmaster_key_00 = {KEY}\n', f'{KEY[:32]} = {KEY[32:]}\n')
        for data in (*(line.encode() for line in lines), b'NSO0', b'int x;\0', b'\xff\xfe', b'x' * (4 << 20)):
            self.assertIsNotNone(audit_public.content_problem(data), data[:40])
        self.assertIsNone(audit_public.content_problem('int main(void) { return 0; }   // Ünïcode\n'.encode()))

    def test_history(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            def git(*arguments: str) -> None:
                author = ['-c', 'user.name=t', '-c', 'user.email=t@example.invalid']
                subprocess.run(['git', '-C', folder, *author, *arguments], capture_output=True, check=True)

            old = Path(folder) / 'old.c'
            git('init')
            old.write_text(f'header_key = {KEY}\n')
            git('add', '-A')
            git('commit', '-m', 'a key by mistake')
            old.unlink()
            (Path(folder) / 'link').symlink_to('old.c')
            git('add', '-A')
            repository = Repository(Path(folder))
            self.assertEqual([path for path, _ in audit_public.audit(repository, history=False)[0]], ['link'])
            self.assertEqual({path for path, _ in audit_public.audit(repository, history=True)[0]}, {'link', 'old.c'})

    def test_this_repository(self) -> None:
        self.assertEqual(audit_public.audit(Repository(REPO), history=False)[0], set())


if __name__ == '__main__':
    unittest.main()
