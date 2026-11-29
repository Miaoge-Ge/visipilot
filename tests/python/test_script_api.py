import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import visipilot as vp
from visipilot import script_api
from visipilot.runner import run


class ScriptSurface(unittest.TestCase):
    def test_key_and_literal_dispatch(self):
        with patch.object(script_api._engine, 'key') as key, patch.object(script_api._engine, 'type_text') as text:
            vp.type('ESC')
            vp.type(vp.Key.ESC)
            vp.type(vp.Key.WIN + 'D')
            vp.type(vp.Key.CTRL + vp.Key.SHIFT + 'S')
            text.assert_called_once_with('ESC')
            self.assertEqual([c.args for c in key.call_args_list], [('ESC',), ('WIN', 'D'), ('CTRL', 'SHIFT', 'S')])

    def test_wheel_direction(self):
        with patch.object(script_api._engine, '_wheel') as scroll:
            vp.wheel(vp.WHEEL.DOWN, 3)
            vp.wheel(vp.WHEEL.UP, 2)
            self.assertEqual([c.args for c in scroll.call_args_list], [(-3,), (2,)])
            with self.assertRaises(ValueError):
                vp.wheel(vp.WHEEL.DOWN, -1)

    def test_runner_surface(self):
        self.assertEqual(os.environ.get('VISIPILOT_BACKEND'), 'fake')
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp, 'input.py')
            script.write_text('''setAutoWaitTimeout(0.02)
assert getAutoWaitTimeout() == 0.02
assert not exists("missing.png") and not exists("missing.png", 0)
for operation in (exist, wait, waitVanish, hover, hower, click, rightClick, doubleClick):
    try:
        operation("missing.png")
    except FindFailed as err:
        assert err.code
    else:
        raise AssertionError(operation)
type("ESC")
type(Key.ESC)
type(Key.WIN + "D")
paste("中文\\n第二行")
wheel(WHEEL.DOWN, 3)
wheel(WHEEL.UP, 1)
wait(0.01)
''', encoding='utf-8')
            self.assertEqual(run(str(script)), 0)

    def test_invalid_wait(self):
        for bad in (-1, float('inf'), float('nan')):
            with self.assertRaises(ValueError):
                vp.setAutoWaitTimeout(bad)
            with self.assertRaises(ValueError):
                vp.wait(bad)


if __name__ == '__main__':
    unittest.main()
