import json
import tempfile
import unittest
from pathlib import Path

from visipilot.assets import inspect


class ProjectChecks(unittest.TestCase):
    def test_saved_files_only(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / '测试.vpt'
            (root / 'scripts').mkdir(parents=True)
            (root / 'images').mkdir()
            (root / 'visipilot.json').write_text(json.dumps({'entry':'scripts/main.py'}))
            (root / 'scripts/main.py').write_text('raise RuntimeError("must never execute")\nclick("images/no.png")\nprint("ordinary.png")\n')
            (root / 'helper.py').write_text('if :\n')
            (root / 'images/unused.png').touch()
            result = inspect(root)
            self.assertFalse(result['ok'])
            self.assertEqual(result['entry'],'scripts/main.py')
            self.assertEqual(result['scripts'],2)
            self.assertEqual(result['unused'],['images/unused.png'])
            self.assertEqual([(row['file'],row['line']) for row in result['diagnostics']], [('helper.py',1),('scripts/main.py',2)])
            (root / 'helper.py').write_text('pass\n')
            (root / 'images/no.png').touch()
            self.assertTrue(inspect(root)['ok'])
            (root / 'visipilot.json').write_text('{"entry":"../outside.py"}')
            self.assertFalse(inspect(root)['ok'])


if __name__ == '__main__':
    unittest.main()
