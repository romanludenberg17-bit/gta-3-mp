#!/usr/bin/env python3
"""UPnP test: a fake router (IGD description + SOAP control endpoint) and a
fake "what is my IP" service; runs the server with -upnp and checks that it
maps the UDP port, reports the addresses, and removes the mapping on exit.

    python3 tests/test_upnp.py path/to/gta3mp-server [wrapper...]
"""
import http.server
import os
import random
import re
import signal
import subprocess
import sys
import threading
import time

calls = []

DESC = """<?xml version="1.0"?>
<root xmlns="urn:schemas-upnp-org:device-1-0"><device>
<deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType>
<deviceList><device><deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType>
<deviceList><device><deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType>
<serviceList><service>
<serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>
<controlURL>/ctl/IPConn</controlURL>
</service></serviceList></device></deviceList></device></deviceList></device></root>"""


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def _send(self, code, body, ctype='text/xml'):
        b = body.encode()
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        if self.path == '/desc.xml':
            self._send(200, DESC)
        elif self.path == '/ip':
            self._send(200, '203.0.113.7', 'text/plain')
        else:
            self._send(404, '')

    def do_POST(self):
        n = int(self.headers.get('Content-Length', 0))
        body = self.rfile.read(n).decode()
        action = self.headers.get('SOAPAction', '').strip('"').split('#')[-1]
        calls.append((self.path, action, body))
        if self.path != '/ctl/IPConn':
            return self._send(404, '')
        if action == 'GetExternalIPAddress':
            return self._send(200, '<s:Envelope><s:Body><u:GetExternalIPAddressResponse>'
                              '<NewExternalIPAddress>203.0.113.7</NewExternalIPAddress>'
                              '</u:GetExternalIPAddressResponse></s:Body></s:Envelope>')
        self._send(200, f'<s:Envelope><s:Body><u:{action}Response/></s:Body></s:Envelope>')


def main():
    srv_cmd = sys.argv[1:]
    httpd = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
    hport = httpd.server_address[1]
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    env = dict(os.environ, GTA3MP_UPNP_LOCATION=f'http://127.0.0.1:{hport}/desc.xml',
               GTA3MP_PUBLIC_IP_URL=f'http://127.0.0.1:{hport}/ip')
    port = random.randint(20000, 40000)
    p = subprocess.Popen(srv_cmd + ['-p', str(port), '-upnp'], env=env, stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    out = []
    t0 = time.time()
    while time.time() - t0 < 30:
        line = p.stdout.readline()
        if not line:
            break
        out.append(line)
        if '/quit' in line:
            break
    p.stdin.write('/quit\n')
    p.stdin.flush()
    try:
        rest, _ = p.communicate(timeout=30)
    except subprocess.TimeoutExpired:
        p.kill()
        rest, _ = p.communicate()
    text = ''.join(out) + (rest or '')
    actions = [a for _, a, _ in calls]
    add = [b for _, a, b in calls if a == 'AddPortMapping']
    ok = True

    def check(cond, what):
        nonlocal ok
        print(('  ok   ' if cond else '  FAIL ') + what)
        ok &= bool(cond)

    check(add and f'<NewExternalPort>{port}</NewExternalPort>' in add[0]
          and '<NewProtocol>UDP</NewProtocol>' in add[0]
          and re.search(r'<NewInternalClient>127\.0\.0\.1</NewInternalClient>', add[0]),
          'AddPortMapping UDP with our port and LAN address')
    check('GetExternalIPAddress' in actions, 'GetExternalIPAddress asked')
    check(f'IP 203.0.113.7   порт {port}' in text, 'public address printed')
    check(f'UPnP: порт {port} открыт' in text, 'UPnP success reported')
    check('DeletePortMapping' in actions, 'mapping removed on /quit')
    check('server stopped' in text, 'clean shutdown')
    check(f'listening on UDP 127.0.0.1:{port}' in text, 'socket bound to the router-facing address')
    if not ok:
        print(text)
    print('test_upnp:', 'PASS' if ok else 'FAIL')
    httpd.shutdown()
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
