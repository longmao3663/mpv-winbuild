# SPDX-License-Identifier: GPL-2.0-or-later
import json,sys
from pathlib import Path
src=Path(__file__).resolve().parent
j=json.loads((src/'candidate-runtime-lock.json').read_text())
assert j['schema']==1 and len(j['dlls'])==140
def wide(s):
 return 'L'+json.dumps(s.replace('/','\\'))
f=j['film']
records=[f'inline constexpr const wchar_t* film_path={wide(f["path"])};',
         f'inline constexpr uint64_t film_size={f["size"]}ull;',
         f'inline constexpr uint64_t film_sample={f["sample_bytes"]}ull;',
         f'inline constexpr const char* film_first="{f["first_sha256"]}";',
         f'inline constexpr const char* film_last="{f["last_sha256"]}";',
         f'inline constexpr const wchar_t* runtime_path={wide(j["runtime_dir"])};',
         'inline constexpr FilePin runtime_files[]={']
for row in j['dlls']:
 assert Path(row['name']).name==row['name'] and len(row['sha256'])==64
 records.append('{'+wide(row['name'])+','+str(row['size'])+'ull,"'+row['sha256']+'"},')
records.append('};')
Path('candidate-pins.inc').write_bytes(('\n'.join(records)+'\n').encode())
