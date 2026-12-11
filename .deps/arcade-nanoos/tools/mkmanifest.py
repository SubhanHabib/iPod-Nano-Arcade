#!/usr/bin/env python3
"""Write manifest.napp for an Arcade app bundle (the way NanoApps' build_apps.py does).

usage: mkmanifest.py <nanoapps dir> <bundle dir> <folder id> <label> [bundle id]
  folder id: the stable identity is hb.<folder id> (nanoosarcade, nanoosarcadebeta)
  label:     the home-screen name (Arcade, Arcade Beta)
  bundle id: default org.nanoapps.<folder id>
The bundle dir must already hold app.hbapp and icon.bin; run again whenever either changes."""
import hashlib, subprocess, sys, tempfile
from pathlib import Path

nanoapps, bundle_dir, folder, label = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], sys.argv[4]
bundle_id = sys.argv[5] if len(sys.argv) > 5 else 'org.nanoapps.' + folder
tools = nanoapps / 'tools'
sys.path.insert(0, str(tools))
from build_apps import HBSCREEN, HBLAYOUT, HBAP, HBSD, SCREEN, sbid_for   # noqa: E402
from package_app import manifest_for                                       # noqa: E402

sbid = sbid_for(folder)
if len(sbid) > 20 or len(label) > 23:
    sys.exit('identity or label too long')
app_id = 0x10000000 | (int.from_bytes(hashlib.sha256(bundle_id.encode()).digest()[:4], 'little') & 0x0fffffff)
with tempfile.TemporaryDirectory() as td:
    appf = Path(td) / (folder + '.app')
    subprocess.run([sys.executable, str(tools / 'mkapp.py'), 'bundle', str(appf), '--id', hex(app_id), '--kind', '2',
                    '--sbid', sbid, '--name', sbid, '--label-id', hex(app_id), '--label-tag', hex(HBAP),
                    '--label-text', label, '--screen-id', str(HBSCREEN), '--layout-id', str(HBLAYOUT),
                    '--screen-tag', hex(HBSD), '--screen', str(SCREEN)], check=True, stdout=subprocess.DEVNULL)
    m = manifest_for(appf.read_bytes(), (bundle_dir / 'app.hbapp').read_bytes(), (bundle_dir / 'icon.bin').read_bytes())
(bundle_dir / 'manifest.napp').write_bytes(m)
print(f'{bundle_dir / "manifest.napp"}: {sbid} "{label}" {len(m)} bytes')
