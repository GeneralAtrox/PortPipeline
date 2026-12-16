"""Start llama-server hidden for the black-box runner and stop it cleanly.
Nearest existing: tools/qa/vlm_server.py - this local CLI also owns the desktop task's marker files.
"""
import argparse
import ctypes as c
import json
import os
import subprocess as sp
import time
import urllib.request as http
from pathlib import Path

import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.qa import vlm_server


def interrupt(process):
    """Ctrl+C to the server's own hidden console, so it unloads in order; then end it if it has not."""
    k = c.windll.kernel32
    k.FreeConsole()
    if k.AttachConsole(process.pid):
        k.SetConsoleCtrlHandler(None, True)
        k.GenerateConsoleCtrlEvent(0, 0)
        try:
            process.wait(18)
        except sp.TimeoutExpired:
            pass
        k.FreeConsole()
    if process.poll() is None:
        process.terminate()
        process.wait()


def serve(command, port, seconds):
    hidden = sp.STARTUPINFO()
    hidden.dwFlags = sp.STARTF_USESHOWWINDOW
    hidden.wShowWindow = 0
    for name in ('server.stop', 'server.ready'):
        Path(name).unlink(missing_ok=True)
    with open('llama.log', 'w') as log:
        process = sp.Popen(command, stdin=sp.DEVNULL, stdout=log, stderr=log,
                           creationflags=sp.CREATE_NEW_CONSOLE, startupinfo=hidden)
        Path('server.pid').write_text(str(process.pid))
        try:
            for _ in range(seconds):
                if process.poll() is not None or Path('server.stop').exists():
                    break
                if not Path('server.ready').exists():
                    try:
                        with http.urlopen(f'http://127.0.0.1:{port}/health', timeout=2) as reply:
                            Path('server.ready').write_bytes(reply.read())
                    except OSError:
                        pass
                time.sleep(1)
        finally:
            if process.poll() is None:
                interrupt(process)
            Path('server.done').write_text(str(process.returncode))
            Path('server.ready').unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--run-dir', default='.', help='folder for the logs and marker files')
    vlm_server.server_options(parser, local=True)
    parser.add_argument('--port', type=int, default=vlm_server.PORT)
    parser.add_argument('--seconds', type=int, default=1800)
    args = parser.parse_args(argv)
    args.local, args.remote_port = True, args.port
    vlm_server.apply_preset(args)
    command = vlm_server.server_command(args)
    if args.print_command:
        print(json.dumps(command))
        return command
    os.chdir(args.run_dir)
    serve(command, args.port, args.seconds)


if __name__ == '__main__':
    main()
