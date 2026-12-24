"""hosttest/update_server.py - stands for GitHub's releases, and for all that can go wrong with them.

    python3 update_server.py PORT CERT KEY MODE VERSION NRO

Serves <url>/latest/download/update.txt and <url>/download/v<VERSION>/BeetleAdventureRacing.nro over TLS, each behind a redirect, as
GitHub does. MODE is "ok" or one fault: 404, 500, badtext, huge, silent (the connection is accepted and nothing comes), hang (update.txt
stops half way), slow (the .nro at 1 MB/s), half (the .nro breaks off, every time), once (only the first time), wrong (one byte differs),
length (another size than published), html (a page instead of the .nro), loop (redirects without end), away (a redirect to another host).
Each request is a line on stdout.
"""
import hashlib, socket, ssl, sys, threading, time

port, cert, key, mode, version, nro = int(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5], open(sys.argv[6], 'rb').read()
text = f'adventure-run-nx 1\nversion={version}\nsize={len(nro)}\nsha256={hashlib.sha256(nro).hexdigest()}\n'.encode()
asked = 0


def answer(c, status, headers=(), body=b''):
    c.sendall(f'HTTP/1.1 {status} X\r\n'.encode() + b''.join(f'{h}\r\n'.encode() for h in headers) + b'\r\n' + body)


def serve(raw, context):
    global asked
    try:
        if mode == 'silent':
            time.sleep(60)
            return
        c = context.wrap_socket(raw, server_side=True)
        request = b''
        while b'\r\n\r\n' not in request:
            piece = c.recv(4096)
            if not piece:
                return
            request += piece
        path = request.split(b' ')[1].decode()
        print(path, flush=True)
        program = path.endswith('.nro')
        if mode in ('404', '500'):
            return answer(c, mode, ['Content-Length: 4'], b'nope')
        if mode == 'loop':
            return answer(c, 302, [f'Location: https://localhost:{port}{path}', 'Content-Length: 0'])
        if mode == 'away':
            return answer(c, 302, ['Location: https://example.com/update.txt', 'Content-Length: 0'])
        if not path.startswith('/file/'):
            return answer(c, 302, [f'Location: https://localhost:{port}/file{path}', 'Content-Length: 0'])
        if not program:
            if mode == 'badtext':
                return answer(c, 200, ['Content-Length: 9'], b'<html>\n\0\xff')
            if mode == 'huge':
                return answer(c, 200, ['Content-Length: 99999999'], b'x' * 100000)
            if mode == 'hang':
                answer(c, 200, [f'Content-Length: {len(text)}'], text[:20])
                time.sleep(60)
                return
            return answer(c, 200, [f'Content-Length: {len(text)}'], text)
        asked += 1
        data = nro
        if mode == 'wrong':
            data = nro[:5000] + bytes([nro[5000] ^ 1]) + nro[5001:]
        if mode == 'html':
            return answer(c, 200, ['Content-Type: text/html'], b'<html>sorry</html>')
        if mode == 'length':
            return answer(c, 200, [f'Content-Length: {len(nro) + 1}'], nro + b'x')
        if mode == 'half' or (mode == 'once' and asked == 1):
            return answer(c, 200, [f'Content-Length: {len(nro)}'], data[:len(nro) // 2])
        answer(c, 200, [f'Content-Length: {len(nro)}'])
        for i in range(0, len(data), 1 << 16):
            c.sendall(data[i:i + (1 << 16)])
            if mode == 'slow':
                time.sleep(1 / 16)
    except (OSError, ssl.SSLError) as e:
        print('!', e, flush=True)
    finally:
        try:
            c.close()
        except Exception:
            raw.close()


context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(cert, key)
listener = socket.create_server(('127.0.0.1', port), reuse_port=False)
while True:
    s, _ = listener.accept()
    threading.Thread(target=serve, args=(s, context), daemon=True).start()
