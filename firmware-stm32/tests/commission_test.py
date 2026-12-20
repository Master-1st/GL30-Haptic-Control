from contextlib import redirect_stdout
import io
from itertools import chain
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import commission


ADDRESS = 0x20000200
UID = (0x12345678, 0x9ABCDEF0, 0x10203040)
END = b"\x1a"
READ_UID = b"read_memory 0x1fff7590 32 3" + END
READ_BOX = b"read_memory 0x20000200 32 12" + END
REQUEST = b"write_memory 0x20000204 32 {0x414c4947}" + END


def heartbeat(token):
    return f"write_memory 0x{ADDRESS + 8:08x} 32 {{0x{token:08x}}}".encode("ascii") + END


def read_reply(*words):
    return " ".join(f"0x{word:08x}" for word in words).encode("ascii") + END


def mailbox(*, magic=0x474C3131, uid=UID, token=0, ready=1, stage=0, bridge_off=1,
            zero=0.25):
    angle, direction = struct.unpack("<II", struct.pack("<ff", zero, -1.0))
    return read_reply(magic, 0, token, ready, stage, 0, *uid, angle, direction, bridge_off)


STARTED = (mailbox(), END, END)
RUNNING = (*STARTED, mailbox(token=1, ready=0, stage=1, bridge_off=0), END)
RESULT = mailbox(token=2, ready=0, stage=2)
SUCCESS = (*RUNNING, RESULT, RESULT, END)


class CommissionTests(unittest.TestCase):
    def setUp(self):
        directory = self.enterContext(TemporaryDirectory(prefix="gl30-commission-", dir=Path.cwd()))
        self.output = Path(directory) / "commissioned.local.h"
        self.sock = MagicMock(spec=commission.socket.socket)
        self.sock.__enter__.return_value = self.sock
        self.enterContext(patch.object(commission.socket, "create_connection", return_value=self.sock))
        self.clock = SimpleNamespace(monotonic=Mock(return_value=0.0), sleep=Mock())
        self.enterContext(patch.object(commission, "time", self.clock))
        self.enterContext(redirect_stdout(io.StringIO()))

    def commands(self):
        return [call.args[0] for call in self.sock.sendall.call_args_list]

    def run_move(self, replies):
        self.sock.recv.side_effect = chain((read_reply(*UID),), replies)
        commission.run(commission.Link(self.sock), ADDRESS, True, self.output)

    def assert_aborted(self):
        self.assertEqual(self.commands()[-1:], [heartbeat(0)])
        self.assertFalse(self.output.exists())

    def test_default_cli_is_read_only(self):
        map_file = self.output.with_suffix(".map")
        map_file.write_text(f"  g_gl30_align_box 0x{ADDRESS:08x} Data 48\n", encoding="ascii")
        self.sock.recv.side_effect = (read_reply(*UID), mailbox())
        with patch.object(sys, "argv", ["commission.py"]), \
                patch.object(commission, "MAP", map_file), \
                patch.object(commission, "HEADER", self.output):
            commission.main()

        self.assertEqual(self.commands(), [READ_UID, READ_BOX])
        self.assertFalse(self.output.exists())

    def test_invalid_preflight_never_writes(self):
        cases = (
            ("UID mismatch", mailbox(uid=(UID[0], UID[1], UID[2] + 1))),
            ("wrong magic", mailbox(magic=0)),
            ("not ready", mailbox(ready=0)),
            ("bridge enabled", mailbox(bridge_off=0)),
        )
        for reason, initial in cases:
            with self.subTest(reason=reason):
                self.sock.reset_mock()
                with self.assertRaises(RuntimeError):
                    self.run_move((initial,))
                self.assertEqual(self.commands(), [READ_UID, READ_BOX])
                self.assertFalse(self.output.exists())

    def test_existing_local_header_prevents_any_write(self):
        self.output.write_bytes(b"existing calibration\n")
        with self.assertRaises(FileExistsError):
            self.run_move((mailbox(),))
        self.assertEqual(self.commands(), [READ_UID, READ_BOX])
        self.assertEqual(self.output.read_bytes(), b"existing calibration\n")

    def test_success_writes_one_request_and_one_local_header(self):
        self.run_move(SUCCESS)

        self.assertEqual(self.commands(), [
            READ_UID, READ_BOX, heartbeat(1), REQUEST, READ_BOX, heartbeat(2),
            READ_BOX, READ_BOX, heartbeat(0),
        ])
        header = self.output.read_text(encoding="ascii")
        for index, word in enumerate(UID):
            self.assertIn(f"#define GL30_UNIT_UID{index} 0x{word:08x}u", header)
        self.assertIn("#define GL30_ELECTRICAL_ZERO_RAD (2.500000000e-01f)", header)
        self.assertIn("#define GL30_PHASE_DIRECTION (-1.0f)", header)

    def test_unverified_sweep_results_are_discarded(self):
        done_without_running = mailbox(token=1, ready=0, stage=2)
        done_with_bridge_on = mailbox(token=2, ready=0, stage=2, bridge_off=0)
        cases = (
            ("live sweep", (*STARTED, done_without_running, END)),
            ("Inconsistent result", (*RUNNING, RESULT, mailbox(token=2, ready=0, stage=2, zero=0.5), END)),
            ("bridge confirmed off", (*RUNNING, done_with_bridge_on, done_with_bridge_on, END)),
        )
        for reason, replies in cases:
            with self.subTest(reason=reason):
                self.sock.reset_mock()
                with self.assertRaisesRegex(RuntimeError, reason):
                    self.run_move(replies)
                self.assert_aborted()

    def test_disconnect_attempts_to_clear_heartbeat_and_saves_nothing(self):
        with self.assertRaisesRegex(RuntimeError, "transport error"):
            self.run_move((*RUNNING, b"", b""))
        self.assert_aborted()

    def test_timeout_clears_heartbeat_and_saves_nothing(self):
        def replies():
            yield from RUNNING[:-1]
            self.clock.monotonic.return_value = 9.0
            yield END  # Acknowledge the last heartbeat as the deadline expires.
            yield END  # Acknowledge the heartbeat shutdown.

        with self.assertRaisesRegex(RuntimeError, "timeout"):
            self.run_move(replies())
        self.assert_aborted()

    def test_second_result_at_or_after_deadline_is_rejected(self):
        started_at = 25.0

        def replies(elapsed):
            yield from SUCCESS[:-2]
            self.clock.monotonic.return_value = started_at + elapsed
            yield RESULT
            yield END

        for elapsed in (8.0, 8.03):
            with self.subTest(elapsed=elapsed):
                self.sock.reset_mock()
                self.clock.monotonic.return_value = started_at
                self.output = self.output.with_name(f"result-{elapsed:g}.h")
                with self.assertRaisesRegex(RuntimeError, "timeout|deadline"):
                    self.run_move(replies(elapsed))
                self.assert_aborted()

    def test_header_created_during_sweep_is_preserved(self):
        def replies():
            yield from SUCCESS[:-1]
            self.output.write_bytes(b"other calibration\n")
            yield END

        with self.assertRaises(FileExistsError):
            self.run_move(replies())
        self.assertEqual(self.commands()[-1:], [heartbeat(0)])
        self.assertEqual(self.output.read_bytes(), b"other calibration\n")


if __name__ == "__main__":
    unittest.main()
