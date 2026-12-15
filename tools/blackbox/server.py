"""Start llama-server hidden for the black-box runner and stop it cleanly. Importing this never starts inference.
Nearest existing: tools/qa/magnus_vlm.py - holds a server over ssh for one command; this one runs on the test
machine itself, for the desktop task, with the image and context settings the benchmark used.

  py -3.12 server.py [--run-dir DIR] [--server llama-server.exe] [--model M.gguf] [--mmproj P.gguf]

In the run folder it writes llama.log, server.pid, server.ready and server.done, and it stops when a file
server.stop appears or after --seconds.
"""
import argparse
import ctypes as c
import os
import subprocess as sp
import time
import urllib.request as http
from pathlib import Path

MODEL, MMPROJ = 'Lumine2-EN.Q4_K_M.gguf', 'Lumine2-EN.mmproj-Q8_0.gguf'
PORT = 11568


def server_command(parallel=2, ctx_size=8192, server='llama-server', model=MODEL, mmproj=MMPROJ,
                   port=PORT, image_max_tokens=256):
    if parallel < 1:
        raise ValueError('parallel must be positive')
    return [
        server, '--host', '127.0.0.1', '--port', str(port), '--no-webui',
        '-m', model, '--mmproj', mmproj,
        '-ngl', '99', '--parallel', str(parallel), '--cont-batching',
        '--ctx-size', str(max(ctx_size, 2048 * parallel)),      # the slots share it
        '--cache-type-k', 'q8_0', '--cache-type-v', 'q8_0',
        '--flash-attn', 'on', '-b', '1024', '-ub', '512', '--cache-ram', '0',
        '--fit', 'off', '--reasoning', 'off', '--alias', 'lumine2-en',
        '--image-max-tokens', str(image_max_tokens),
        # Slot actions need a save path, even for erase, which writes nothing.
        '--slots', '--slot-save-path', '.',
    ]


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
    parser.add_argument('--server', default=os.environ.get('LLAMA_SERVER', 'llama-server'))
    parser.add_argument('--model', default=MODEL, help='relative to --run-dir')
    parser.add_argument('--mmproj', default=MMPROJ, help='relative to --run-dir')
    parser.add_argument('--port', type=int, default=PORT)
    parser.add_argument('--parallel', type=int, default=2)
    parser.add_argument('--ctx-size', type=int, default=8192)
    parser.add_argument('--image-max-tokens', type=int, default=256)
    parser.add_argument('--seconds', type=int, default=1800, help='the server is stopped after this long')
    args = parser.parse_args(argv)
    os.chdir(args.run_dir)
    command = server_command(args.parallel, args.ctx_size, args.server, args.model, args.mmproj,
                             args.port, args.image_max_tokens)
    serve(command, args.port, args.seconds)


if __name__ == '__main__':
    main()
