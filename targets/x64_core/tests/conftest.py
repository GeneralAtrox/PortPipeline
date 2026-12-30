"""Keep pytest's fault reporter on for all guest operations."""
import faulthandler
import sys

import pytest


@pytest.fixture(scope="session", autouse=True)
def unicorn_windows_initialization(pytestconfig):
    if sys.platform != "win32" or not faulthandler.is_enabled():
        yield
        return
    import unicorn
    if unicorn.__version__ != "2.1.4" or not pytestconfig.pluginmanager.hasplugin("faulthandler"):
        yield
        return
    from _pytest.faulthandler import fault_handler_stderr_fd_key
    import vexref

    # CPython's first-chance reporter runs before Unicorn's own Windows
    # handler. Only the page-size query commits the initial translation
    # buffer. Preserve pytest's duplicated descriptor across capture.
    fd = pytestconfig.stash[fault_handler_stderr_fd_key]
    initialize = vexref.initialize

    def startup(vm):
        faulthandler.disable()
        try:
            initialize(vm)
        finally:
            faulthandler.enable(file=fd)

    with pytest.MonkeyPatch.context() as patch:
        patch.setattr(vexref, "initialize", startup)
        yield
