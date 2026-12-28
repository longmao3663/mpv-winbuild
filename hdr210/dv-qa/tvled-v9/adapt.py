# SPDX-License-Identifier: GPL-2.0-or-later
"""Change only the sample host. Keep Kodi and Windows HDR bodies byte-identical."""
from pathlib import Path
import sys

src = Path(sys.argv[1])
host = (src / 'host-rate.hpp').read_text(encoding='utf8')
start = host.index('  inline bool currentFixedMode()')
end = host.index('  inline bool bind()', start)
Path('offline.hpp').write_text(host[:start] + '''
  inline bool offlineMode = false;
  inline bool currentFixedMode() { return offlineMode; }
''' + host[end:], encoding='utf8')
entry = (src / 'hdr-wcg-enhanced-main.cpp').read_bytes()
# No sample command dispatcher (even disarmed preflight queries hardware).
begin = entry.index(b'int wmain(')
check = entry.index(b'  DX::CDolbyVisionOutput exact;',begin)
end = entry.index(b'if(argc==2&&!wcscmp(argv[1],L"--mock-lease-check"))',check)
Path('offline-entry.inc').write_bytes(entry[:begin]+b'int exact_check(){\n'+entry[check:end])

