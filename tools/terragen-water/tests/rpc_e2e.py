"""Run tgwater --rpc against a mock Terragen RPC server speaking the real wire
format (4-byte LE length + JSON-RPC 2.0, reply then close)."""
import json, socket, subprocess, sys, threading

KNOWN = {"name", "scale", "feature_scale", "seed", "contrast", "brightness", "input_node",
         "ripple_scale", "ripple_amount", "flow_speed", "flow_direction",
         "displacement_shader", "foam_shader"}
log, nodes = [], {}

def handle(conn):
    with conn:
        n = int.from_bytes(conn.recv(4), "little")
        data = b""
        while len(data) < n:
            data += conn.recv(n - len(data))
        req = json.loads(data)
        m, p = req["method"], req["params"]
        log.append(m)
        if m == "root": res = "1"
        elif m == "create_child":
            nid = str(100 + len(nodes)); nodes[nid] = p[1]
            res = "0" if p[1] == "cloud_layer_v2" else nid   # simulate an unknown class
        elif m == "param_names": res = sorted(KNOWN)
        elif m == "set_param_from_string": res = None
        else:
            conn.sendall(json.dumps({"jsonrpc": "2.0", "id": req["id"],
                "error": {"code": -32601, "message": "Method not found"}}).encode()); return
        conn.sendall(json.dumps({"jsonrpc": "2.0", "id": req["id"], "result": res}).encode())

srv = socket.socket(); srv.bind(("127.0.0.1", 0)); srv.listen(64)
port = srv.getsockname()[1]
def loop():
    while True:
        try: c, _ = srv.accept()
        except OSError: return
        threading.Thread(target=handle, args=(c,), daemon=True).start()
threading.Thread(target=loop, daemon=True).start()

exe = sys.argv[1]
r = subprocess.run([exe, "waterfall", "--rpc", "--validate", "--port", str(port), "--quiet"],
                   capture_output=True, text=True, timeout=30)
print(r.stdout, r.stderr)
assert r.returncode == 3, "expected exit 3 (unknown class + unknown params reported)"
assert "could not create: Waterfall mist" in r.stdout
assert "unknown param (skipped): Fall water.ripple_amount" not in r.stdout   # known in mock
assert "created" in r.stdout and "root" in log and "create_child" in log

# No server => clean error, not a crash.
r = subprocess.run([exe, "stream", "--rpc", "--port", "1", "--quiet"], capture_output=True, text=True, timeout=30)
assert r.returncode == 1 and "cannot connect" in r.stderr, r.stderr
print("rpc e2e ok")
