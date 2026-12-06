"""Build a NanoApps Data directory from cartridge images, cartridge ZIPs and single-track PS1 discs."""

import argparse
from contextlib import contextmanager
from pathlib import Path
import re
import runpy
import shutil
import tempfile
from zipfile import ZipFile

SYSTEMS = {'.md': 'Genesis', '.gen': 'Genesis', '.bin': 'Genesis',
           '.gb': 'Pocket', '.gbc': 'Pocket', '.gba': 'Advance', '.cue': 'PS1'}
HERE = Path(__file__).resolve().parent
DISC_PREPARER = HERE / 'ps1/prepare-disc.py'
if not DISC_PREPARER.is_file():
    DISC_PREPARER = HERE / 'prepare-disc.py'


@contextmanager
def open_cartridge(path, member):
    if member is None:
        with path.open('rb') as source:
            yield source
    else:
        with ZipFile(path) as archive, archive.open(member) as source:
            yield source


def find_games(folder):
    games = {}

    def add(path, member=None):
        name = Path(member) if member else path
        extension = name.suffix.lower()
        system = SYSTEMS.get(extension)
        if not system or (member is not None and system == 'PS1'):
            return
        if system == 'Genesis':
            # The Nano core checks this header too. The extension .md also means
            # Markdown, and .bin occurs in every raw PS1 disc pair.
            with open_cartridge(path, member) as source:
                if source.read(0x104)[0x100:] != b'SEGA':
                    return
        # Prefer an unpacked copy if the same cartridge is also in a ZIP.
        variant = extension if system == 'Pocket' else ''
        key = (name.stem.casefold(), variant)
        titles = games.setdefault(system, {})
        if key not in titles or member is None:
            titles[key] = (path, member, name.stem)

    for path in sorted(folder.rglob('*'), key=lambda p: str(p).casefold()):
        if not path.is_file() or any(s.startswith(('.', '__MACOSX')) for s in path.relative_to(folder).parts):
            continue
        if path.suffix.lower() == '.zip':
            with ZipFile(path) as archive:
                for member in archive.namelist():
                    if not any(s.startswith(('.', '__MACOSX')) for s in Path(member).parts):
                        add(path, member)
        else:
            add(path)
    return games


def stage(source, destination):
    if destination.exists():
        raise FileExistsError(f'Choose a new staging directory: {destination}')
    games = find_games(source)
    if not games:
        raise ValueError('No supported games found')
    prepare_disc = runpy.run_path(str(DISC_PREPARER))['prepare']
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as temp:
        data = Path(temp) / 'Data'
        data.mkdir()
        for system, titles in games.items():
            if len(titles) > 32:
                raise ValueError(f'{system} exceeds 32 titles')
            names = []
            for slot, ((stem, variant), (path, member, title)) in enumerate(sorted(titles.items())):
                game = data / system / 'Games' / f'{slot:02d}'
                if system == 'PS1':
                    prepare_disc(path, game)
                else:
                    game.mkdir(parents=True)
                    with open_cartridge(path, member) as src, (game / 'cart.bin').open('wb') as dest:
                        shutil.copyfileobj(src, dest)
                label = re.sub(r'\s*\((?:USA|Europe|World|Japan|En[,)]|Rev )[^)]*\)', '', title).strip()
                if system == 'Pocket' and (stem, '.gb') in titles and (stem, '.gbc') in titles:
                    label = f'{label or title} ({variant[1:].upper()})'
                label = (label or title).encode('ascii', 'replace').decode()
                names.append(' '.join(label.split())[:76])
            (data / system / 'library.txt').write_text('\n'.join(names) + '\n')
        data.rename(destination)
    return {system: len(titles) for system, titles in games.items()}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('dest', type=Path)
    args = parser.parse_args()
    print(stage(args.source, args.dest))
