"""Sandbox init and maintenance scripts; no device mounts, services or discard."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import socket
import subprocess

OVERLAY = Path(__file__).resolve().parents[1] / 'buildroot-external/board/wd/korra/rootfs-overlay'


def main():
    with TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as sock:
        root = Path(tmp)
        def save(rel, text):
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(text)
            return p

        def script(rel, *args):
            text = (OVERLAY / rel).read_text()
            for path in ('/run/', '/config/', '/proc/', '/sys/', '/sbin/fstrim'):
                text = text.replace(path, tmp + path)
            # No real boot actions in this sandbox, even on a failing health check.
            if rel.endswith('ready'):
                text = text.split('    # Switch CPU')[0] + '    ;;\nesac\n'
            stub = 'mountpoint(){ return 0; }; sleep(){ :; }; sync(){ :; }; logger(){ :; }; curl(){ echo \'{"authenticated":false}\'; };\n'
            return subprocess.run(['sh', '-s', '--', *args], input=stub+text, text=True,
                                  capture_output=True, env={**os.environ, 'DISCARD_LOG':tmp+'/trim.log'})

        hw = save('run/korra-hwd.json', '{"charging":false,"das_locked":false}')
        sock.bind(str(root / 'run/korra-hwd.sock'))
        save('config/korraos/boot-pending', 'try')
        for pid, name in enumerate(['korra-hwd','korra-webd'], 100):
            save(f'run/{name}.pid', str(pid))
            save(f'proc/{pid}/comm', name)
        ready = 'etc/init.d/S99korra-ready'
        save('proc/101/comm','wrong')
        marker = root / 'config/korraos/boot-ok'
        assert script(ready,'start').returncode and not marker.exists()
        save('proc/101/comm','korra-webd')
        assert not script(ready,'start').returncode and marker.stat().st_size > 0
        assert not (root/'config/korraos/boot-pending').exists()
        save('proc/mounts','/dev/sda2 /mnt/data ext4 rw,noatime 0 0\n')
        save('sys/block/sda/queue/discard_max_bytes','1024')
        save('run/korra-time-sync','synced')
        trim = 'usr/sbin/korra-trim'
        last = root/'config/korraos/trim-last-ok'
        cmd = save('sbin/fstrim', '#!/bin/sh\nexit 1\n')
        cmd.chmod(0o755)
        # Unplugged with bat_protect_paused=true must still refuse TRIM (on battery!)
        hw.write_text('{"charging":false,"ac_present":false,"bat_protect_paused":true,"das_locked":false}')
        assert not script(trim,'--due').returncode and not last.exists()
        # Plugged into USB (charging=true, even with bat_protect_paused=true) allows TRIM
        hw.write_text('{"charging":true,"bat_protect_paused":true,"das_locked":false}')
        assert script(trim,'--due').returncode and not last.exists()
        cmd.write_text('#!/bin/sh\necho trim >> "$DISCARD_LOG"\n')
        lock = save('run/korra-fsck/running.pid', '123')
        assert not script(trim,'--due').returncode and not last.exists()
        lock.unlink()
        assert script(trim,'--check').stdout.strip() == 'due' and not last.exists()
        for _ in range(2):
            assert not script(trim,'--due').returncode
        assert int(last.read_text()) > 0 and (root/'trim.log').read_text() == 'trim\n'
        print('Boot health refusal/success, power, fsck, failure, dry run and TRIM cooldown: PASS')


if __name__ == '__main__':
    main()
