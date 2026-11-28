"""`mlc status / health / config / stats / version` end to end: CLI -> Bridge (Python model of the
STM32) -> wire -> the real C device application (mlc_api + mlc_mgmt), in real time."""
import ctypes
import threading
import time

import pytest

from mlc_host import cli
from mlc_host.bridge import Bridge
from test_bridge import FakeBridgePort
from test_mgmt_e2e import devlib  # noqa: F401  (fixture)


class DevicePort(FakeBridgePort):
    def __init__(self, lib):
        super().__init__()
        self.lib, self.h = lib, lib.dev_new(8)
        self.t0 = time.monotonic()
        self.lock = threading.RLock()

    def _sync(self):
        self.lib.dev_set_now(self.h, int((time.monotonic() - self.t0) * 1000))

    def _service(self):
        with self.lock:
            self._sync()
            self.lib.dev_step(self.h)
            buf = ctypes.create_string_buffer(1 << 16)
            n = self.lib.dev_take_tx(self.h, buf, len(buf))
            if n:
                self._emit(buf.raw[:n])

    def _fwd(self, bs):
        with self.lock:
            self.forwarded += len(bs)
            self._sync()
            self.lib.dev_rx(self.h, bs, len(bs))
            self._service()

    def read(self, n):
        self._service()
        return super().read(n)


@pytest.fixture
def board(devlib, monkeypatch):  # noqa: F811
    port = DevicePort(devlib)
    monkeypatch.setattr(cli, "_open", lambda args: Bridge(port))
    return port


def test_status(board, capsys):
    assert cli.main(["status", "--port", "SIM"]) == 0
    out = capsys.readouterr().out
    assert "API 1.1.0" in out and "window 8" in out and "health UP" in out


def test_config_window_then_status(board, capsys, devlib):  # noqa: F811
    assert cli.main(["config", "--port", "SIM", "--window", "4"]) == 0
    assert "window 4" in capsys.readouterr().out
    assert devlib.dev_window(board.h) == 4
    assert cli.main(["config", "--port", "SIM", "--window", "17"]) == 2     # refused, explained
    assert "E_ARG" in capsys.readouterr().out
    assert cli.main(["status", "--port", "SIM"]) == 0                     # new session, same board
    assert "window 4" in capsys.readouterr().out


def test_health_watch_with_load(board, capsys):
    assert cli.main(["health", "--port", "SIM", "--watch", "2", "--load"]) == 0
    lines = [l for l in capsys.readouterr().out.splitlines() if l.startswith("health")]
    assert len(lines) == 3 and all("UP" in l for l in lines)


def test_stats_reset_and_version(board, capsys):
    assert cli.main(["stats", "--port", "SIM", "--reset"]) == 0
    out = capsys.readouterr().out
    assert "msg_received" in out and "counters reset" in out
    assert cli.main(["version", "--port", "SIM"]) == 0
    assert "board API 1.1.0" in capsys.readouterr().out
