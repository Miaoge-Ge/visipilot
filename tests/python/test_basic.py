"""Smoke tests for the ``_visipilot`` extension and the pure (desktop-free) helpers.

Run directly (``python tests/python/test_basic.py``) or through CTest:

    ctest --test-dir build/step13 -R python.basic

The test is plain Python (no pytest) so it works with a bare CPython checkout.
Desktop-dependent assertions are limited to ``initialize()`` with the fake
backend; matching is exercised through the pure file-based helpers.
"""

from __future__ import annotations

import os
import sys
import tempfile


# ---------------------------------------------------------------------------
# Import bootstrap (CTest sets PYTHONPATH to the directory holding _visipilot.pyd)
# ---------------------------------------------------------------------------


def _repo_root() -> str:
    return os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def _bootstrap() -> None:
    try:
        import visipilot  # noqa: F401
        return
    except ImportError:
        pass
    candidates = [
        os.environ.get("VISIPILOT_PYTHON_DIR", ""),
        os.path.join(_repo_root(), "build", "step13", "src", "py"),
    ]
    build_root = os.path.join(_repo_root(), "build")
    if os.path.isdir(build_root):
        for name in sorted(os.listdir(build_root)):
            candidates.append(os.path.join(build_root, name, "src", "py"))
    for candidate in candidates:
        if candidate and os.path.isdir(candidate) and candidate not in sys.path:
            sys.path.insert(0, candidate)


_bootstrap()

import visipilot  # noqa: E402


class SkipTest(Exception):
    """Raised by a check that cannot run on this machine."""


RESULTS: list[tuple[str, bool]] = []


def check(name: str, function) -> None:
    """Run one named check and record PASS/FAIL/SKIP."""
    try:
        function()
    except SkipTest as reason:
        print(f"SKIP {name}: {reason}")
        return
    except Exception as error:  # noqa: BLE001 - report any assertion/exception
        print(f"FAIL {name}: {error!r}")
        RESULTS.append((name, False))
        return
    print(f"PASS {name}")
    RESULTS.append((name, True))


def demo_dir() -> str | None:
    """Locate the Step 12 demo PNGs without hard-coding an absolute path."""
    override = os.environ.get("VISIPILOT_DEMO_DIR", "")
    if override and os.path.isdir(override):
        return override
    candidates = [os.path.join(_repo_root(), "build", "step12", "demo")]
    build_root = os.path.join(_repo_root(), "build")
    if os.path.isdir(build_root):
        for name in sorted(os.listdir(build_root)):
            candidates.append(os.path.join(build_root, name, "demo"))
    required = ("screenshot.png", "target.png")
    for candidate in candidates:
        if all(os.path.isfile(os.path.join(candidate, item)) for item in required):
            return candidate
    return None


def demo_file(name: str) -> str:
    """Return a demo PNG path or raise SkipTest."""
    directory = demo_dir()
    if directory is None:
        raise SkipTest("build/step12/demo PNGs are missing")
    path = os.path.join(directory, name)
    if not os.path.isfile(path):
        raise SkipTest(f"missing demo image: {path}")
    return path


def expect_find_failed(function):
    """Run ``function`` and require an ``visipilot.FindFailed``; return the exception."""
    try:
        function()
    except visipilot.FindFailed as error:
        return error
    raise AssertionError("expected visipilot.FindFailed")


# ---------------------------------------------------------------------------
# Checks
# ---------------------------------------------------------------------------


def check_version() -> None:
    assert visipilot.version() == visipilot.__version__, visipilot.version()
    assert visipilot.version().count(".") == 2, visipilot.version()


def check_key_constants() -> None:
    assert visipilot.Key.CTRL == "CTRL"
    assert visipilot.Key.ENTER == "ENTER"
    assert visipilot.Key.F12 == "F12"
    assert visipilot.KeyModifier.SHIFT == "SHIFT"


def check_pattern_construction() -> None:
    target = demo_file("target.png")
    pattern = visipilot.Pattern(target, similar=0.9)
    assert pattern.path == target
    assert abs(pattern.similarity - 0.9) < 1e-9
    chained = pattern.similar(0.8)
    assert abs(chained.similarity - 0.8) < 1e-9
    assert abs(pattern.similarity - 0.8) < 1e-9
    assert pattern.exact() is not None
    error = expect_find_failed(lambda: visipilot.Pattern(os.path.join(target, "..", "nope.png")))
    assert error.code in {"ImageDecodeFailed", "NotFound"}


def check_initialize_twice() -> None:
    with tempfile.TemporaryDirectory() as directory:
        settings = os.path.join(directory, "settings.json")
        visipilot.initialize(settings)
        assert visipilot.Screen() is not None
        # Settings survive until re-initialized; a second initialize reloads defaults.
        visipilot.Settings.MinSimilarity = 0.95
        assert abs(visipilot.Settings.MinSimilarity - 0.95) < 1e-9
        visipilot.initialize(settings)
        assert abs(visipilot.Settings.MinSimilarity - 0.7) < 1e-9


def check_screen_api() -> None:
    screen = visipilot.Screen()
    bounds = screen.get_bounds()
    assert set(bounds) == {"x", "y", "w", "h"}, bounds
    assert bounds["w"] > 0 and bounds["h"] > 0, bounds
    assert screen.get_number() == 0
    region = screen.region(10, 20, 30, 40)
    assert region.get_bounds() == {"x": 10, "y": 20, "w": 30, "h": 40}, region.get_bounds()
    assert (region.x, region.y, region.w, region.h) == (10, 20, 30, 40)


def check_screen_errors() -> None:
    screen = visipilot.Screen()
    error = expect_find_failed(lambda: screen.find("no-such-image.png"))
    assert error.code == "NotFound", error.code
    error = expect_find_failed(screen.capture)
    assert error.code == "CaptureFailed", error.code
    assert screen.exists("no-such-image.png") is False


def check_settings_roundtrip() -> None:
    original = (
        visipilot.Settings.MinSimilarity,
        visipilot.Settings.MoveMouseDelay,
        visipilot.Settings.ClickDelay,
        visipilot.Settings.WaitScanRate,
        visipilot.Settings.AutoWaitTimeout,
    )
    visipilot.Settings.MinSimilarity = 0.83
    visipilot.Settings.MoveMouseDelay = 0.25
    visipilot.Settings.ClickDelay = 0.05
    visipilot.Settings.WaitScanRate = 5.0
    visipilot.Settings.AutoWaitTimeout = 1.5
    assert abs(visipilot.Settings.MinSimilarity - 0.83) < 1e-9
    assert abs(visipilot.Settings.MoveMouseDelay - 0.25) < 1e-9
    assert abs(visipilot.Settings.ClickDelay - 0.05) < 1e-9
    assert abs(visipilot.Settings.WaitScanRate - 5.0) < 1e-9
    assert abs(visipilot.Settings.AutoWaitTimeout - 1.5) < 1e-9
    (
        visipilot.Settings.MinSimilarity,
        visipilot.Settings.MoveMouseDelay,
        visipilot.Settings.ClickDelay,
        visipilot.Settings.WaitScanRate,
        visipilot.Settings.AutoWaitTimeout,
    ) = original


def check_input_timing_settings() -> None:
    """The eight millisecond timing properties read/write and reject out-of-range values."""
    names = (
        "MouseMoveDelayMs",
        "MouseClickHoldMs",
        "MouseDoubleClickIntervalMs",
        "MousePostClickDelayMs",
        "KeyPressDurationMs",
        "KeyIntervalMs",
        "TextTypingIntervalMs",
        "ScrollDelayMs",
    )
    defaults = (250, 40, 120, 20, 30, 20, 10, 50)
    for name, expected in zip(names, defaults):
        assert getattr(visipilot.Settings, name) == expected, (name, getattr(visipilot.Settings, name))

    originals = tuple(getattr(visipilot.Settings, name) for name in names)
    try:
        for index, name in enumerate(names):
            setattr(visipilot.Settings, name, 7 + index)
        for index, name in enumerate(names):
            assert getattr(visipilot.Settings, name) == 7 + index, name

        # 边界值合法。
        visipilot.Settings.MouseMoveDelayMs = 0
        visipilot.Settings.ScrollDelayMs = 5000
        assert visipilot.Settings.MouseMoveDelayMs == 0
        assert visipilot.Settings.ScrollDelayMs == 5000

        # 越界抛 ValueError（不是静默钳制）。
        for name, bad in (("MouseMoveDelayMs", -1), ("KeyIntervalMs", 5001)):
            try:
                setattr(visipilot.Settings, name, bad)
            except ValueError:
                pass
            else:
                raise AssertionError(f"{name} must reject {bad} with ValueError")
    finally:
        for name, value in zip(names, originals):
            setattr(visipilot.Settings, name, value)


def check_image_path() -> None:
    with tempfile.TemporaryDirectory() as directory:
        visipilot.ImagePath.add(directory)
        assert any(os.path.normcase(entry) == os.path.normcase(directory)
                   for entry in visipilot.ImagePath.entries())
        visipilot.ImagePath.remove(directory)
        assert not any(os.path.normcase(entry) == os.path.normcase(directory)
                       for entry in visipilot.ImagePath.entries())
        visipilot.ImagePath.clear()
        assert visipilot.ImagePath.entries() == []


def check_find_in_image_hit() -> None:
    source = demo_file("screenshot.png")
    target = demo_file("target.png")
    match = visipilot.find_in_image(source, target, 0.7)
    assert set(match) >= {"x", "y", "w", "h", "score"}, match
    assert abs(match["x"] - 240) <= 2, match
    assert abs(match["y"] - 140) <= 2, match
    assert abs(match["w"] - 120) <= 2, match
    assert abs(match["h"] - 48) <= 2, match
    assert match["score"] > 0.9, match


def check_find_in_image_miss() -> None:
    source = demo_file("screenshot.png")
    other = demo_file("other.png")
    error = expect_find_failed(lambda: visipilot.find_in_image(source, other, 0.9))
    assert error.code == "NotFound", error.code
    assert error.detail, "FindFailed.detail must not be empty"
    assert "NotFound" in str(error)


def check_pattern_algorithm() -> None:
    target = demo_file("target.png")
    pattern = visipilot.Pattern(target, similar=0.9)
    assert pattern.algorithm_name == "auto", pattern.algorithm_name
    chained = pattern.algorithm("CCOEFF")  # case-insensitive, returns self or a new Pattern
    assert pattern.algorithm_name == "ccoeff", pattern.algorithm_name
    assert chained is not None
    pattern.algorithm("auto")
    assert pattern.algorithm_name == "auto", pattern.algorithm_name
    try:
        pattern.algorithm("bogus")
    except ValueError:
        pass
    else:
        raise AssertionError("Pattern.algorithm must reject an unknown algorithm")


def check_find_in_image_algorithm() -> None:
    source = demo_file("screenshot.png")
    target = demo_file("target.png")
    for algorithm in ("auto", "sqdiff", "ccorr", "ccoeff", "CCOEFF_NORMED"):
        match = visipilot.find_in_image(source, target, 0.7, algorithm=algorithm)
        assert match["score"] >= 0.9, (algorithm, match)
        assert abs(match["x"] - 240) <= 2, (algorithm, match)
        assert abs(match["y"] - 140) <= 2, (algorithm, match)
    error = expect_find_failed(
        lambda: visipilot.find_in_image(source, target, 0.7, algorithm="bogus")
    )
    assert error.code == "InvalidArgument", error.code

    # Module-level find() accepts the same algorithm= keyword; an unknown name is
    # rejected (as InvalidArgument) before any screen capture is attempted.
    error = expect_find_failed(lambda: visipilot.find(target, algorithm="bogus"))
    assert error.code == "InvalidArgument", error.code


def check_click_api() -> None:
    for name in ("click", "click_at", "double_click", "right_click", "middle_click"):
        assert callable(getattr(visipilot, name)), name
    # Fake backend: no desktop capture needed for an absolute-point click.
    visipilot.click_at(5, 6, hold_ms=1, move_delay_ms=0, post_click_ms=0)
    try:
        visipilot.click_at(1, 2, button="bogus")
    except ValueError:
        pass
    else:
        raise AssertionError("invalid button should raise ValueError")


def check_input_actions() -> None:
    visipilot.move_to(5, 6)
    visipilot.scroll_at(5, 6, 2)
    visipilot.mouse_down(5, 6)
    visipilot.mouse_up(5, 6)
    visipilot.drag_drop(5, 6, 15, 16, hold_ms=1)
    visipilot.key("CTRL", "S")
    assert callable(visipilot.hotkey)
    assert callable(visipilot.scroll)


def check_threads() -> None:
    assert visipilot.get_threads() >= 1
    visipilot.set_threads(2)
    assert visipilot.get_threads() == 2
    visipilot.set_threads(0)
    assert visipilot.get_threads() >= 1


def check_api_styles() -> None:
    visipilot.configure_api("native")
    assert hasattr(visipilot, "double_click")
    assert not hasattr(visipilot, "doubleClick")
    assert "type" not in visipilot.__all__
    visipilot.configure_api("compat")
    assert hasattr(visipilot, "doubleClick")
    assert not hasattr(visipilot, "double_click")
    assert "type" in visipilot.__all__
    visipilot.configure_api("both")
    assert hasattr(visipilot, "double_click") and hasattr(visipilot, "doubleClick")


def check_not_initialized() -> None:
    target = demo_file("target.png")
    visipilot.shutdown()
    try:
        visipilot.find(target)
    except visipilot.NotInitialized as error:
        assert error.code == "NotInitialized", error.code
    else:
        raise AssertionError("expected visipilot.NotInitialized after shutdown()")
    # Pure helpers keep working without a runtime.
    source = demo_file("screenshot.png")
    assert visipilot.find_in_image(source, target, 0.7)["score"] > 0.9


def main() -> int:
    os.environ.setdefault("VISIPILOT_BACKEND", "fake")

    check("version", check_version)
    check("key_constants", check_key_constants)

    with tempfile.TemporaryDirectory() as directory:
        settings = os.path.join(directory, "settings.json")
        visipilot.initialize(settings)
        check("initialize_twice", check_initialize_twice)
        check("screen_api", check_screen_api)
        check("screen_errors", check_screen_errors)
        check("click_api", check_click_api)
        check("input_actions", check_input_actions)
        check("threads", check_threads)
        check("settings_roundtrip", check_settings_roundtrip)
        check("input_timing_settings", check_input_timing_settings)
        check("image_path", check_image_path)
        check("pattern_construction", check_pattern_construction)
        check("pattern_algorithm", check_pattern_algorithm)
        check("find_in_image_hit", check_find_in_image_hit)
        check("find_in_image_algorithm", check_find_in_image_algorithm)
        check("find_in_image_miss", check_find_in_image_miss)
        check("not_initialized", check_not_initialized)
        check("api_styles", check_api_styles)

    visipilot.shutdown()

    failed = [name for name, passed in RESULTS if not passed]
    print(f"{len(RESULTS) - len(failed)}/{len(RESULTS)} checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
