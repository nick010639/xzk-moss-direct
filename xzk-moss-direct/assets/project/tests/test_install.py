"""Exercise real esptool v4 write/verification logic against RAM, never open a serial port."""
import hashlib
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch, Mock
import zlib

from esptool.targets.esp32c3 import ESP32C3StubLoader
import board
import pairing
import start


class RamChip(ESP32C3StubLoader):
    def __init__(self):
        self.secure_download_mode = False
        self.flash = bytearray([17]) * board.SIZE
        self.addresses = []
        self.erases = 0

    def erase_flash(self):
        assert not self.addresses
        self.erases += 1
        self.flash[:] = b"\xff" * board.SIZE

    def get_secure_boot_enabled(self):
        return False

    def get_flash_encryption_enabled(self):
        return False

    def get_encrypted_download_disabled(self):
        return False

    def get_chip_revision(self):
        return 4

    def get_minor_chip_version(self):
        return 4

    def flash_id(self):
        return 0x1640ef

    def flash_defl_begin(self, size, compressed, address):
        self.addresses.append(address)
        self.blocks = []
        return (compressed + self.FLASH_WRITE_SIZE - 1) // self.FLASH_WRITE_SIZE

    def flash_defl_block(self, block, seq, timeout):
        self.blocks.append(block)

    def flash_defl_finish(self, reboot, timeout):
        data = zlib.decompress(b"".join(self.blocks))
        offset = self.addresses[-1]
        self.flash[offset:offset+len(data)] = data

    def read_flash(self, offset, length):
        return bytes(self.flash[offset:offset+length])

    def flash_md5sum(self, address, size):
        return hashlib.md5(self.read_flash(address, size)).hexdigest()


class InstallerTests(unittest.TestCase):
    def test_reject_wrong_board_and_secure_boot(self):
        s3 = Mock(CHIP_NAME="ESP32-S3")
        with self.assertRaises(board.Stop):
            board.identify(s3)
        s3.run_stub.assert_not_called()
        c3 = RamChip()
        c3.get_secure_boot_enabled = lambda: True
        with self.assertRaises(board.Stop):
            board.identify(c3)

    def test_capacity_gate(self):
        chip = RamChip()
        chip.flash_id = lambda: 0x1740ef
        chip.run_stub = lambda: chip
        with patch("esptool.cmds.chip_id"), patch("esptool.cmds.flash_id"):
            with self.assertRaises(board.Stop):
                board.identify(chip)
        self.assertFalse(chip.addresses)

    def test_reject_invalid_image(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp)
            image = root / board.FILES[0]
            image.parent.mkdir()
            image.write_bytes(b"no")
            with self.assertRaises(board.Stop):
                board.checked_images(root)

    def test_real_esptool_in_memory(self):
        chip = RamChip()
        images = board.checked_images()
        with patch.object(chip, "read_flash", wraps=chip.read_flash) as reads:
            board.program(chip, images)
            self.assertTrue(all(c.args[1] < board.SIZE for c in reads.call_args_list))
        self.assertEqual(chip.erases, 0)
        self.assertEqual(chip.addresses, [0, 0x8000, 0x10000])
        expected = bytearray([17]) * board.SIZE
        for offset, _, data in images:
            expected[offset:offset+len(data)] = data
        self.assertEqual(chip.flash, expected)

    def test_install_from_detection_to_reboot_with_no_confirmation_input(self):
        from contextlib import redirect_stdout
        import io
        target = board.Target("COM8", ("serial", "test-board"))
        chip = RamChip()
        chip.run_stub = lambda: chip
        chip.flash_set_parameters = Mock()
        chip.hard_reset = Mock()
        chip._port = Mock()
        with patch("board.sys.stdin.isatty", return_value=True), patch("board.device", return_value=target), \
                patch("esptool.detect_chip", return_value=chip), patch("esptool.cmds.chip_id") as cid, \
                patch("esptool.cmds.flash_id") as fid, patch("serial.Serial") as serial, \
                patch("builtins.input", side_effect=AssertionError("unexpected input")), redirect_stdout(io.StringIO()):
            self.assertEqual(board.install(target), target)
        cid.assert_called_once()
        fid.assert_called_once()
        chip.flash_set_parameters.assert_called_once_with(board.SIZE)
        self.assertEqual(chip.erases, 0)
        chip.hard_reset.assert_called_once()
        chip._port.close.assert_called_once()
        serial.assert_not_called()

    def test_refuse_encryption_and_no_stub(self):
        for flag in ("secure_download_mode", "get_flash_encryption_enabled"):
            chip = RamChip()
            chip.run_stub = Mock()
            setattr(chip, flag, True if flag == "secure_download_mode" else lambda: True)
            with self.assertRaises(board.Stop):
                board.identify(chip)
            chip.run_stub.assert_not_called()
            self.assertEqual(chip.erases, 0)


    def test_transfer_and_reboot(self):
        target = board.Target("COM4",("serial","test"))
        new = board.Target("COM5",target.identity)
        body = pairing.packet("模拟网络","simulated","unit-test")
        self.assertEqual(len(body),920)
        raw = bytes.fromhex(body[5:].decode("ascii"))
        self.assertEqual(raw[:12],"模拟网络".encode())
        self.assertEqual(raw[33:42],b"simulated")
        self.assertEqual(raw[98:107],b"unit-test")
        self.assertEqual(raw[452],35)
        self.assertEqual(zlib.crc32(raw[:-4]),int.from_bytes(raw[-4:],"little"))
        with patch("board.device",return_value=new),patch("serial.Serial") as serial,patch("pairing.time.sleep"):
            wire=serial.return_value.__enter__.return_value
            wire.read_until.side_effect=[b"boot\n",b"PAPERBOT-DIRECT/1\n",b"SAVED\n"]
            wire.write.side_effect=len
            pairing.provision(target,body,True)
            serial.assert_called_once()
            self.assertEqual(serial.call_args.args[0],"COM5")
            self.assertEqual([c.args[0] for c in wire.write.call_args_list],[b"\nDIRECT?\n",body])

    def test_reject_wrong_profile_and_no_retry(self):
        target = board.Target("COM4",("serial","test"))
        body = pairing.packet("test","simulated","unit-test")
        for reply,lines in (([b"PAPERBOT-MOSS/1\n"],1),([b"PAPERBOT-DIRECT/1\n",b"BUSY\n"],2),
                            ([b"PAPERBOT-DIRECT/1\n",OSError()],2)):
            with patch("board.device",return_value=target),patch("serial.Serial") as serial:
                wire=serial.return_value.__enter__.return_value
                wire.read_until.side_effect=reply
                wire.write.side_effect=len
                with self.assertRaises(ValueError):
                    pairing.provision(target,body)
                self.assertEqual(wire.write.call_count,lines)
                serial.assert_called_once()

    def test_cancel_before_write(self):
        with patch("board.preflight"),patch("board.wait_for_usb"),patch("builtins.input",return_value="n"), \
             patch("board.install") as install, patch("start.collect") as collect:
            start.run("install")
            install.assert_not_called()
            collect.assert_not_called()

    def test_do_not_flash_for_wifi_or_status(self):
        with patch("board.wait_for_usb"),patch("board.install") as install,patch("start.collect") as collect, \
             patch("pairing.provision") as send,patch("pairing.status") as status:
            start.run("status")
            collect.assert_not_called()
            start.run("wifi")
            install.assert_not_called()
            send.assert_called_once()
            self.assertEqual(status.call_count,2)

    def test_usb_identity(self):
        port=Mock(vid=0x303a,pid=0x1001,device="COM5",serial_number="mock")
        with patch("serial.tools.list_ports.comports",return_value=[port,port]):
            with self.assertRaises(board.Stop):
                board.device()
        with patch("serial.tools.list_ports.comports",return_value=[port]):
            with self.assertRaises(board.Stop):
                board.device(board.Target("COM5",("serial","other")))

    def test_bad_fields(self):
        for field,value in [("ssid","网"*11),("password","short"),("key",""),("key","bad\ntext"),
                            ("voice","V"*97),("volume",66)]:
            options=dict(ssid="test",password="password",key="unit-test")
            options[field]=value
            with self.assertRaises(ValueError):
                pairing.packet(**options)
