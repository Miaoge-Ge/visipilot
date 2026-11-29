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


class AssetResolution(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name, 'demo.vpt')
        self.root.mkdir()
        self.write('main.py', 'pass')

    def write(self, filename, text=''):
        path = self.root / filename
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')
        return path

    def scan(self, script):
        self.write('main.py', script)
        return inspect(self.root)

    def test_middle_and_scroll_aliases(self):
        result = self.scan('middleClick("m.bmp")\nmiddle_click(image="n.jpg")\nscroll("s.png", -1)')
        self.assertEqual([d['line'] for d in result['diagnostics']], [1, 2, 3])

    def test_find_in_image_checks_both_inputs(self):
        result = self.scan('findInImage("frame", "button")\nfind_in_image(target_path="other.tif", source_path="scene.gif")')
        self.assertEqual([d['message'] for d in result['diagnostics']],
                         ['Missing image: frame', 'Missing image: button', 'Missing image: scene.gif', 'Missing image: other.tif'])

    def test_module_and_function_import_aliases(self):
        result = self.scan('import visipilot as vp\nfrom sikuli import Pattern as P\nvp.find("one.jpg")\nvp.click(P(path="two.png").exact())')
        self.assertEqual([d['line'] for d in result['diagnostics']], [3, 4])

    def test_false_positives_in_unrelated_calls(self):
        result = self.scan('import re as vp\nfrom other import click\nvp.find("a.png")\nclick("b.png")\n"hello".find("c.png")\npage.click("d.png")\ncapture("output.png")\ntype("text.png")')
        self.assertTrue(result['ok'], result)

    def test_resolved_screen_and_region_receivers(self):
        result = self.scan('import visipilot as v\ns = v.Screen()\ns.find("one.png")\ns.region(0,0,100,100).double_click(target="two.png")')
        self.assertEqual([d['line'] for d in result['diagnostics']], [3, 4])

    def test_straight_line_paths_and_alias_assignment(self):
        self.write('images/button.gif')
        result = self.scan('prefix: str = "images/"\nBUTTON = prefix + "button.gif"\nf = find\nf(BUTTON)\nBUTTON = unknown()\nf(BUTTON)')
        self.assertTrue(result['ok'], result)
        self.assertEqual(result['unused'], [])

    def test_local_binding_isolation(self):
        result = self.scan('def user(click):\n    click("user.png")\nclick("real.png")\ndef f():\n    path = "local.png"\n    find(path)\nfind(path)')
        self.assertEqual([d['line'] for d in result['diagnostics']], [3, 6])

    def test_uncertain_branch_does_not_invent_a_known_path(self):
        result = self.scan('if choose():\n    name="a.png"\nelse:\n    name="b.png"\nfind(name)')
        self.assertTrue(result['ok'], result)

    def test_unicode_diagnostic_columns_are_character_based(self):
        source = '说明 = "🚀"; click("no.png")'
        result = self.scan(source)
        self.assertEqual(result['diagnostics'][0]['column'], source.index('"no.png"') + 1)

    def test_directory_escape_is_detected_even_when_file_exists(self):
        Path(self.temp.name, 'outside.png').touch()
        row = self.scan('click("../outside.png")')['diagnostics'][0]
        self.assertEqual(row['code'], 'invalid-path')
        self.assertEqual(row['severity'], 'error')

    def test_external_absolute_image_gives_portability_warning(self):
        outside = Path(self.temp.name, 'outside.png')
        outside.touch()
        result = self.scan(f'click({str(outside)!r})')
        self.assertTrue(result['ok'], result)
        self.assertEqual(result['diagnostics'][0]['code'], 'external-image')
        self.assertEqual(result['diagnostics'][0]['severity'], 'warning')

    def test_empty_or_embedded_nul_paths_are_reported(self):
        result = self.scan('click("")\nfind("a\\x00b.png")')
        self.assertEqual([d['code'] for d in result['diagnostics']], ['invalid-path', 'invalid-path'])

    def test_manifest_json_error_location(self):
        self.write('visipilot.json', '{\n    "entry": INVALID\n}')
        row = inspect(self.root)['diagnostics'][0]
        self.assertEqual((row['file'], row['line'], row['column'], row['code']), ('visipilot.json', 2, 14, 'manifest-json'))

    def test_virtualenv_boundary_and_formats(self):
        self.write('env/pyvenv.cfg')
        self.write('env/Lib/broken.py', 'if :')
        self.write('nested.vpt/main.py', 'if :')
        self.write('images/view.tiff')
        self.write('images/item.GIF')
        result = self.scan(r'click("images\\item.GIF")')
        self.assertEqual((result['ok'], result['scripts'], result['unused']), (True, 1, ['images/view.tiff']))

    def test_explicit_entry_in_hidden_directory(self):
        self.write('visipilot.json', '{"entry":".internal/start.py"}')
        self.write('.internal/start.py', 'if :')
        self.write('.internal/other.py', 'return 9')
        result = inspect(self.root)
        self.assertEqual(result['scripts'], 2)
        self.assertEqual([d['file'] for d in result['diagnostics']], ['.internal/start.py'])

    def test_syntax_only_and_compile_semantics(self):
        self.write('main.py', 'click("absent.png")')
        self.assertTrue(inspect(self.root, assets=False)['ok'])
        self.write('main.py', 'return 42')
        self.assertEqual(inspect(self.root, assets=False)['diagnostics'][0]['code'], 'script-error')

    def test_cli_from_external_workdir(self):
        import subprocess
        import sys
        self.write('main.py', 'click("missing.png")\nraise RuntimeError("never execute")')
        helper = Path(inspect.__code__.co_filename).resolve()
        result = subprocess.run([sys.executable, '-B', str(helper), str(self.root), '--json'],
                                cwd=self.temp.name, capture_output=True, check=False)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(json.loads(result.stdout)['diagnostics'][0]['code'], 'missing-image')


if __name__ == '__main__':
    unittest.main()
