"""Preserve C1's ordering table and call the ES backend at the native draw boundary."""
from pathlib import Path
root=Path(__file__).resolve().parents[3]
d=root/'build/nano-c1-full'
d.mkdir(exist_ok=True)
s=(root/'build/nano-c1/src/scene.c').read_text()
k='void GLUpdate(void) {'
s=s.replace(k,'extern void gpu_scene(void *, unsigned, const uint16_t *);\n'+k)
a=s.index('        if (!has_background) {',s.index(k))
b=s.index('    if (fade_counter',a)
s=s[:a]+'''        unsigned sky = (sky_color.r << 16) | (sky_color.g << 8) | sky_color.b;
        gpu_scene(context.ot, sky, has_background ? crash_native_pixels : NULL);
    }
'''+s[b:]
(d/'scene.c').write_text(s)
