"""Count executed Nano ARM instructions in a few frames of the verified replay."""
from collections import Counter
from elftools.elf.elffile import ELFFile
import json
from unicorn import UC_HOOK_CODE
from check import BASE

class FrameProfile:
    def __init__(self, elf):
        self.counts = Counter()
        self.samples = []
        self.owners = {}
        with elf.open('rb') as stream:
            symbols = ELFFile(stream).get_section_by_name('.symtab').iter_symbols()
            # Smaller function ranges win if the linker gave a helper an alias.
            functions = sorted(((s['st_size'], s['st_value'] & ~1, s.name) for s in symbols
                               if s['st_info']['type'] == 'STT_FUNC' and s['st_size']),reverse=True)
            for size, start, name in functions:
                for offset in range(start, start+size, 2):
                    self.owners[BASE+offset] = name

    def sample(self, machine, step, frame):
        local = Counter()
        def count(mu, addr, size, data):
            local[addr] += 1
        hook = machine.u.hook_add(UC_HOOK_CODE, count)
        try:
            machine.u.ctl_flush_tb()
            step()
        finally:
            machine.u.hook_del(hook)
            machine.u.ctl_flush_tb()
        self.samples.append({'beach_frame': frame, 'instructions':sum(local.values())})
        self.counts.update(local)

    def write(self, path, sha):
        symbols = Counter()
        for addr, count in self.counts.items():
            symbols[self.owners.get(addr,'(unattributed)')] += count
        path.write_text(json.dumps(dict(app_sha256=sha, samples=self.samples,
            total=sum(symbols.values()), by_function=dict(symbols.most_common())),indent=2)+'\n')
