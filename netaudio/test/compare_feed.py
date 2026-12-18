#!/usr/bin/env python3
"""compare_feed.py <feed.xml> <feedcheck output> — feed.c's reading of a feed against Python's
own XML parser (ElementTree): the channel's title and, for the first episodes with a sound,
title, address, duration and length, the same; the number of episodes, the lesser of the
feed's and feed.c's limit (FEED_ITEMS, read from the first line count)."""
import sys, xml.etree.ElementTree as ET

ITUNES = '{http://www.itunes.com/dtds/podcast-1.0.dtd}'
MEDIA = '{http://search.yahoo.com/mrss/}'

def norm(s): return ' '.join((s or '').split())
def secs(s):
    t = 0
    for part in (s or '').split('.')[0].split(':'):
        if not part.strip().isdigit(): return 0 if t == 0 else t
        t = t * 60 + int(part)
    return t

def main():
    ch = ET.parse(sys.argv[1]).getroot().find('channel')
    want = []
    for it in ch.findall('item'):
        e = it.find('enclosure')
        url = e.get('url') if e is not None else None
        length = int(e.get('length') or 0) if e is not None and (e.get('length') or '').isdigit() else 0
        if not url:
            m = [m for m in it.findall(MEDIA + 'content') if (m.get('type') or '').startswith('audio')]
            url = m[0].get('url') if m else None
        if not url: continue
        want.append((norm(it.findtext('title')), url, secs(it.findtext(ITUNES + 'duration')), length))
    got_title, got = None, []
    for line in open(sys.argv[2], encoding='utf-8', errors='replace'):
        f = line.rstrip('\n').split('\t')
        if f[0] == 'channel': got_title = f[1]
        elif f[0] == 'item': got.append((f[1], f[2], int(f[3]), int(f[4])))
    bad = []
    if norm(ch.findtext('title')) != got_title: bad.append('channel title: %r vs %r' % (got_title, norm(ch.findtext('title'))))
    if len(got) != min(len(want), 60): bad.append('%d episodes, the feed has %d' % (len(got), len(want)))
    for i, (g, w) in enumerate(zip(got, want)):
        for k, name in enumerate(('title', 'url', 'seconds', 'bytes')):
            if k == 0 and g[0] != w[0] and len(g[0].encode()) >= 108 and w[0].startswith(g[0]): continue   # (cut at FEED_TITLE)
            if g[k] != w[k]: bad.append('episode %d %s: %r vs %r' % (i, name, g[k], w[k]))
    print('feed %s: %d episodes, %s' % (sys.argv[1].split('/')[-1], len(got), 'the same as ElementTree' if not bad else 'DIFFERENT'))
    for b in bad[:8]: print('   ', b)
    sys.exit(1 if bad else 0)
main()
