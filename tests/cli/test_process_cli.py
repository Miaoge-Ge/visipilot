"""Exercise the installed or staged CLI with its real Python interpreter."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class ProcessCases(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='visipilot-命令 测试-')
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name)
        self.env = dict(os.environ, VISIPILOT_BACKEND='fake', VISIPILOT_PYTHON_EXE=sys.executable)
        # The package must be discoverable relative to the binary wherever a terminal starts.
        self.env.pop('PYTHONPATH', None)
        self.env.pop('VISIPILOT_PYTHON_DIR', None)
        self.project = self.work / '示例 工程.vpt'
        self.project.mkdir()
        self.entry = self.project / 'main.py'
        self.entry.write_text('import json, sys\nprint(json.dumps(sys.argv[1:], ensure_ascii=False))\n', encoding='utf8')

    def invoke(self, *arguments):
        return subprocess.run([CLI, *map(str, arguments)], cwd=self.work, env=self.env,
                              capture_output=True, encoding='utf8', timeout=30)

    def test_argument_round_trip(self):
        values = ['', '中文 🚀', 'a b\\', 'two\\\\"quotes', '%PATH%', 'literal&text', '--help', '--json']
        result = self.invoke('run', self.project, '--json', '--', *values)
        self.assertEqual(result.returncode, 0, result)
        body = json.loads(result.stdout)
        self.assertEqual(json.loads(body['output'].splitlines()[-1]), values)
        self.assertEqual(Path(body['script']), self.entry)
        self.assertFalse(body['output_truncated'])

    def test_unrelated_cwd_and_streams(self):
        result = self.invoke('run', self.project, '--python', sys.executable, '--log-file', '诊断 日志.log')
        self.assertEqual(result.returncode, 0, result)
        self.assertTrue((self.work / '诊断 日志.log').is_file())

    def test_missing_program_reports_structured_error(self):
        for args in [('run', self.project), ('check', self.project)]:
            with self.subTest(command=args[0]):
                result = self.invoke(*args, '--json', '--python', self.work / '缺少 解释器.exe')
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(json.loads(result.stdout)['error']['code'], 'ScriptError')
                self.assertFalse(result.stderr)

    def test_pass_through_status(self):
        self.entry.write_text('import sys\nprint("child diagnostic", file=sys.stderr)\nsys.exit(37)\n')
        for flags in [(), ('--json',)]:
            with self.subTest(flags=flags):
                result = self.invoke('run', self.entry, *flags)
                self.assertEqual(result.returncode, 37, result)
                if flags:
                    info = json.loads(result.stdout)
                    self.assertEqual(info['exit_code'], 37)
                    self.assertIn('child diagnostic', info['output'])
                else:
                    self.assertIn('child diagnostic', result.stderr)

    def test_bounded_json_with_complete_exit_status(self):
        self.entry.write_text('import sys\nprint("x"*(9*1024*1024))\nsys.exit(7)')
        result = self.invoke('run', self.project, '--json')
        self.assertEqual(result.returncode, 7, result.returncode)
        body = json.loads(result.stdout)
        self.assertTrue(body['output_truncated'])
        self.assertEqual(len(body['output'].encode('utf8')), 8*1024*1024)

    def test_check_uses_selected_python_and_forwards_json(self):
        self.env['VISIPILOT_PYTHON_EXE'] = str(self.work / 'unavailable.exe')
        self.entry.write_text('if :\n', encoding='utf8')
        result = self.invoke('check', self.project, '--python', sys.executable, '--json')
        self.assertEqual(result.returncode, 1, result)
        self.assertEqual(json.loads(result.stdout)['diagnostics'][0]['line'], 1)

    def test_checker_failure_is_still_json(self):
        package = self.work / '替代 包'
        (package / 'visipilot').mkdir(parents=True)
        (package / 'visipilot/assets.py').write_text('raise RuntimeError("checker failed")\n')
        self.env['VISIPILOT_PYTHON_DIR'] = str(package)
        result = self.invoke('check', self.project, '--json')
        self.assertEqual(result.returncode, 1, result)
        self.assertIn('checker failed', json.loads(result.stdout)['error']['detail'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--cli', required=True, type=Path)
    options, other = parser.parse_known_args()
    CLI = str(options.cli.resolve(strict=True))
    unittest.main(argv=[sys.argv[0], *other])
