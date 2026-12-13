"""Exercise link_broker.c (via broker_host) with a real MQTT client (paho-mqtt).
Run: cc -I../main ../main/link_broker.c broker_host.c -o /tmp/broker_host -lpthread && python3 test_link_broker.py /tmp/broker_host"""
import subprocess, sys, time, threading, socket
import paho.mqtt.client as mqtt

PORT = 18841
proc = subprocess.Popen([sys.argv[1], str(PORT)], stdout=subprocess.PIPE, text=True)
lines = []
threading.Thread(target=lambda: [lines.append(l.strip()) for l in proc.stdout], daemon=True).start()
time.sleep(0.3)
fails = 0

def check(cond, what):
    global fails
    print(("ok   " if cond else "FAIL ") + what)
    fails += not cond

def client(cid, user, pw, proto=mqtt.MQTTv311):
    got, rc = [], []
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cid, protocol=proto)
    c.username_pw_set(user, pw)
    c.on_connect = lambda c_, u, f, r, p=None: rc.append(r)
    c.on_message = lambda c_, u, m: got.append((m.topic, m.payload.decode()))
    c.connect("127.0.0.1", PORT, keepalive=5)
    c.loop_start()
    for _ in range(30):
        if rc: break
        time.sleep(0.05)
    return c, got, rc

# wrong password -> refused
c, _, rc = client("ext-a1", "ext-a1", "wrong")
check(rc and rc[0].is_failure, "wrong password refused")
c.loop_stop(); c.disconnect()
time.sleep(1.1)   # auth brake

c, got, rc = client("ext-a1", "ext-a1", "secret")
check(rc and not rc[0].is_failure, "correct password accepted")
check("UP ext-a1" in lines, "on_client up")
r = c.subscribe("evapo/link/a1/#", qos=1); time.sleep(0.2)
c.subscribe("evapo/link/b2/#", qos=0)     # outside prefix: refused (0x80), must not receive
c.publish("evapo/link/a1/hello", '{"outputs":8}', qos=0); time.sleep(0.3)
check(any(l.startswith("PUB ext-a1 evapo/link/a1/hello") for l in lines), "publish reaches master hook")
check(("evapo/link/a1/echo", '{"outputs":8}') in got, "master publish delivered to subscriber")
c.publish("evapo/link/b2/hello", "x", qos=1); time.sleep(0.3)
check(not any("evapo/link/b2" in l for l in lines), "publish outside prefix dropped")

# second client cannot see the first one's topics
c2, got2, rc2 = client("ext-b2", "ext-b2", "secret")
c2.subscribe("evapo/link/#"); time.sleep(0.2)
c.publish("evapo/link/a1/state", "s", qos=1); time.sleep(0.3)
check(not got2, "client cannot subscribe outside its prefix")

# large payload (1.5 KB)
big = "x" * 1500
c.publish("evapo/link/a1/big", big); time.sleep(0.3)
check(("evapo/link/a1/echo", big) in got, "1.5 KB payload round trip")

# same client id again: old session dropped
c3, got3, rc3 = client("ext-a1", "ext-a1", "secret"); time.sleep(0.3)
check(lines.count("UP ext-a1") == 2 and "DOWN ext-a1" in lines, "duplicate id replaces old session")

# kick
c3.subscribe("evapo/link/a1/#"); time.sleep(0.1)
c3.publish("evapo/link/a1/kickme", "1"); time.sleep(0.6)
check(lines.count("DOWN ext-a1") >= 2, "lb_kick drops the client")

# garbage and silent connections
s = socket.create_connection(("127.0.0.1", PORT)); s.sendall(b"\xff\xff\xff\xff\xff\x01"); time.sleep(0.3)
check(s.recv(10) == b"", "garbage closes the socket")
# keepalive timeout: paho c2 keeps pinging, so it must still be up after 9 s
time.sleep(9)
check(lines.count("DOWN ext-b2") == 0, "keepalive pings keep the session")
c2.loop_stop(); time.sleep(8.5)
check(lines.count("DOWN ext-b2") == 1, "silent client dropped after 1.5 x keepalive")

proc.terminate()
print("failures:", fails)
sys.exit(1 if fails else 0)
