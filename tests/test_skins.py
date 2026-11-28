#!/usr/bin/env python3
"""shared/skins.h and gamemodes/rp/skins.lua must list the same skin ids."""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
h = open(os.path.join(ROOT, 'shared/skins.h'), encoding='utf-8').read()
lua = open(os.path.join(ROOT, 'server/gamemodes/rp/skins.lua'), encoding='utf-8').read()
c_ids = [int(m) for m in re.findall(r'/\*\s*(\d+)\s*\*/\s*\{"', h)]
lua_ids = sorted(int(m) for m in re.findall(r'\[(\d+)\]\s*=\s*\{', lua))
prices = {int(i): int(p) for i, p in re.findall(r'\[(\d+)\]\s*=\s*\{\s*"[^"]*",\s*(\d+)', lua)}
ok = c_ids == list(range(len(c_ids))) and lua_ids == c_ids and max(prices, key=prices.get) == 0
print('test_skins: %d skins, Claude is %s -> %s' % (len(c_ids), 'the most expensive' if prices.get(0) == max(prices.values()) else 'NOT the most expensive', 'PASS' if ok else 'FAIL'))
sys.exit(0 if ok else 1)
