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

        # Hardware button combo recovery (korra-net-reset): resets auth.hash, restarts webd,
        # unlocks STA firewall, restores default AP, deduplicates concurrent triggers, preserves other data.
        reset_log = root / 'reset.log'
        for rel, label in (
            ('etc/init.d/S50korra-webd', 'webd'),
            ('usr/sbin/korra-fw', 'fw'),
            ('usr/sbin/korra-net', 'net'),
        ):
            stub_bin = save(rel, f'#!/bin/sh\necho "{label}:$*" >> "$RESET_LOG"\n')
            stub_bin.chmod(0o755)
        cfg_dir = root / 'config/korraos'
        auth_hash = save('config/korraos/auth.hash', '$6$dummy$hash\n')
        auth_tmp = save('config/korraos/.auth.hash.tmp', 'partial\n')
        ssh_key = save('config/korraos/ssh/authorized_keys', 'ssh-ed25519 AAAA test\n')
        app_tok = save('config/korraos/app_tokens.conf', 'token_entry\n')
        user_file = save('mnt/data/photo.jpg', 'keep-me')

        def run_reset():
            text = (OVERLAY / 'usr/sbin/korra-net-reset').read_text()
            for path in ('/run/', '/config/', '/etc/init.d/S50korra-webd', '/usr/sbin/korra-fw', '/usr/sbin/korra-net'):
                text = text.replace(path, tmp + path)
            stub = 'sync(){ :; }; logger(){ :; };\n'
            env = {**os.environ, 'KORRA_CFG_DIR': str(cfg_dir), 'RESET_LOG': str(reset_log)}
            return subprocess.run(['sh', '-s'], input=stub + text, text=True, capture_output=True, env=env)

        # Held lock ignores duplicate trigger without wiping auth.hash or restarting daemons
        lockdir = root / 'run/korra-net-reset.lock'
        lockdir.mkdir(parents=True)
        assert not run_reset().returncode
        assert auth_hash.exists() and not reset_log.exists()
        lockdir.rmdir()

        # Normal trigger deletes auth.hash + .tmp, runs webd -> fw -> net, preserves user & SSH/app-token files
        assert not run_reset().returncode
        assert not auth_hash.exists() and not auth_tmp.exists() and not lockdir.exists()
        assert ssh_key.read_text() == 'ssh-ed25519 AAAA test\n'
        assert app_tok.read_text() == 'token_entry\n'
        assert user_file.read_text() == 'keep-me'
        assert reset_log.read_text().splitlines() == [
            'webd:restart',
            'fw:set enabled=1 sta_http=1 sta_https=1 sta_ssh=1 sta_smb=1',
            'net:reset',
        ]

        # Running again with auth.hash already absent still restarts webd and restores fw/net
        reset_log.unlink()
        assert not run_reset().returncode
        assert reset_log.read_text().splitlines() == [
            'webd:restart',
            'fw:set enabled=1 sta_http=1 sta_https=1 sta_ssh=1 sta_smb=1',
            'net:reset',
        ]
        print('Hardware reset combo (password + firewall + AP, lock guard, zero data loss): PASS')


if __name__ == '__main__':
    main()
