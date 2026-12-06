"""Compile PAL Crash GOOL instructions using the pinned C1 semantics and the player's own scripts."""
from pathlib import Path
from collections import Counter
import hashlib
import json
import re
import struct
import sys

here = Path(__file__).resolve().parent
root = here.parents[2]
data, out = map(Path, sys.argv[1:])
up = root / '.deps/crash-c1/src'
source = (up / 'gool.c').read_text()
scripts = set()
words = set()
for page in sorted(data.glob('*/*')):
    if page.name == 'nsd':
        continue
    raw = page.read_bytes()
    magic, kind, _, count = struct.unpack_from('<HHII', raw)
    if magic != 0x1234 or kind != 0:
        continue
    for i in range(count):
        offset, = struct.unpack_from('<I', raw, 16 + i*4)
        magic, _, kind, items = struct.unpack_from('<4I', raw, offset)
        if magic != 0x100ffff or kind != 11 or items < 2:
            continue
        start, end = struct.unpack_from('<2I', raw, offset+20)
        assert 0 <= start <= end <= len(raw)-offset and (end-start)%4==0
        script = raw[offset+start:offset+end]
        if script not in scripts:
            scripts.add(script)
            words.update(w for w, in struct.iter_unpack('<I', script))
assert scripts and words
words = sorted(words)
assert len(words) < 65535
pattern = 'int GoolObjectInterpret(gool_object *obj, uint32_t flags, gool_state_ref *transition) {'
begin = source.index(pattern)
end = source.index('#undef a', begin)
function = source[begin:end]
decls = function[function.index('  gool_object *recipient;'):function.index('#ifdef CFLAGS_EXTENSIONS')]
decls = decls.replace('gool_object *recipient;', 'gool_object *recipient = NULL;').replace('int res;', 'int res=0;')
types = []
def lift_union(match):
    fields, name = match.groups()
    types.append(f'typedef union {{{fields}}} operands_{name};')
    return f'operands_{name} {name};'
decls = re.sub(r'union \{([^}]+)\} (r[12]);', lift_union, decls)
defines = decls[decls.index('#define a '):]
decls = decls[:decls.index('#define a ')]
cases = function[function.index('    case 0:'):function.index('\n    }\n#ifdef CFLAGS_EXTENSIONS\n    res')]
tokens = list(re.finditer(r'^    case (\w+):', cases, re.M))
ops = {}
for n in range(len(tokens)-1, -1, -1):
    code = cases[tokens[n].end():tokens[n+1].start() if n+1 < len(tokens) else len(cases)].strip()
    if not code or 'fall through!!!' in code:
        code += '\n'+ops[int(tokens[n+1].group(1),0)]
    ops[int(tokens[n].group(1), 0)] = code
size = 1 << (len(words)*2-1).bit_length()
table = [0]*size
lines = ['typedef int (*compiled_op)(gool_object *,uint32_t *,gool_state_ref *);',
         'unsigned gool_native_steps, gool_missing_word, gool_missing_count;',
         'extern void crash_fail(void);', *types, defines, '#define flags (*flags_ptr)']
sign = '(gool_object *obj, uint32_t *flags_ptr, gool_state_ref *transition)'
for i, word in enumerate(words):
    op = word >> 24
    # C1 ignores unknown opcodes. Preserve that behavior for literal padding in the asset.
    body = ops.get(op, '')
    lines += [f'static int script_op_{i}{sign} {{',
              f'const uint32_t instruction = 0x{word:08x}u, opcode={op};', decls,
              'do {', body, '} while(0); return res; }']
    mix = (word ^ (word >> 16))*0x9e3779b1 & 0xffffffff
    k = (mix ^ (mix >> 16)) & (size-1)
    while table[k]:
        k = (k+1) & (size-1)
    table[k] = i+1
lines += ['#undef flags', '\n'.join('#undef '+x for x in ('a','r','sa','sr','src','b','l','sb','sl','dst')),
          'static const struct {uint32_t word; compiled_op run;} native_words[] = {']
lines += [f'{{0x{word:08x}u,script_op_{i}}},' for i,word in enumerate(words)]
lines += ['};','static const uint16_t native_index[] = {']
lines += [','.join(map(str,table[i:i+32]))+',' for i in range(0,size,32)]
lines += ['};',pattern, '''  for (;;) {
    uint32_t word = *obj->pc++;
    uint32_t mix = (word ^ (word >> 16)) * 0x9e3779b1u;
    unsigned slot = (mix ^ (mix >> 16)) & (sizeof(native_index)/sizeof(*native_index)-1);
    while (native_index[slot]) {
      unsigned candidate = native_index[slot]-1;
      if (native_words[candidate].word == word) {
        int result = native_words[candidate].run(obj,&flags,transition);
        ++gool_native_steps;
        if (ISCODE(result)) return result;
        break;
      }
      slot = (slot+1) & (sizeof(native_index)/sizeof(*native_index)-1);
    }
    if (!native_index[slot]) { gool_missing_word=word; ++gool_missing_count; crash_fail(); }
  }
}''']
source = source[:begin]+'\n'.join(lines)+'\n'+source[end:]
(out/'gool-compiled.c').write_text('#include "device_alloc.h"\n'+source)
(out/'script-inventory.json').write_text(json.dumps(dict(distinct_scripts=len(scripts),
    distinct_words=len(words),total_words=sum(len(s)//4 for s in scripts),
    scripts=sorted(hashlib.sha256(s).hexdigest() for s in scripts)),indent=2)+'\n')
