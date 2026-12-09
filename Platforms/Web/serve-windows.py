import functools
import http.server
import sys
import threading
import webbrowser

root, port = sys.argv[1], int(sys.argv[2])
handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=root)
with http.server.ThreadingHTTPServer(("127.0.0.1", port), handler) as server:
    url = f"http://127.0.0.1:{port}/"
    print(f"[Levye] Serving {root} at {url} (Ctrl+C to stop).", flush=True)
    threading.Thread(target=webbrowser.open, args=(url,), daemon=True).start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
