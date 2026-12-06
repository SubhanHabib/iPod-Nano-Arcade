"""Run the ARM NanoApps GL calls against a real macOS OpenGL compatibility context."""

import ctypes as C
import struct
import os
from collections import Counter
from PIL import Image
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_R0
from check import REGS


class GLPanel:
    def __init__(self, machine):
        self.machine = machine
        self.api = api = C.CDLL("/System/Library/Frameworks/OpenGL.framework/OpenGL")
        self.calls = Counter()
        self.pot_only = os.environ.get("NANO_TEST_POT_TEXTURES") == "1"
        self.pending_error = 0
        self.ctx = None
        self.open_view()
        # The ARM app and its SDK wrappers share the soft-float PCS. The host
        # replaces the SDK GL entry points, including pointer marshalling.
        specs = {
            "glClear": "i",
            "glClearColor": "ffff",
            "glViewport": "iiii",
            "glMatrixMode": "i",
            "glLoadIdentity": "",
            "glOrthof": "ffffff",
            "glDisable": "i",
            "glEnable": "i",
            "glTexEnvi": "iii",
            "glDisableClientState": "i",
            "glEnableClientState": "i",
            "glBindBuffer": "ii",
            "glBindTexture": "ii",
            "glTexParameteri": "iii",
            "glPixelStorei": "ii",
            "glVertexPointer": "iiiP",
            "glTexCoordPointer": "iiiP",
            "glDrawArrays": "iii",
            "glColorPointer": "iiiP",
            "glScissor": "iiii",
            "glBlendFunc": "ii",
            "glDeleteTextures": "iD",
            "glGenTextures": "iO",
            "glGenBuffers": "iO",
            "glBufferData": "iiBi",
            "glBufferSubData": "iiiB",
            "glTexImage2D": "iiiiiiiiB",
            "glTexSubImage2D": "iiiiiiiiB",
            "glGetError": "",
            "glLoadMatrixf": "M",
            "glScalef": "fff",
            "glAlphaFunc": "if",
            "glReadPixels": "iiiiiiO",
        }
        for name, sig in specs.items():
            if name not in machine.syms:
                continue
            addr = machine.syms[name] & ~1

            def hook(mu, pc, size, _, name=name, sig=sig):
                stack = mu.reg_read(UC_ARM_REG_SP)
                words = [mu.reg_read(reg) for reg in REGS][: len(sig)]
                if len(sig) > 4:
                    words.extend(
                        struct.unpack("<" + "I" * (len(sig) - 4), mu.mem_read(stack, 4 * (len(sig) - 4)))
                    )
                args = []
                outputs = []
                for kind, x in zip(sig, words):
                    if kind == "i":
                        args.append(C.c_int(x))
                    elif kind == "f":
                        value = struct.unpack("<f", struct.pack("<I", x))[0]
                        args.append(C.c_double(value) if name == "glOrthof" else C.c_float(value))
                    elif kind == "P":
                        args.append(C.c_void_p(x))
                    elif kind == "M":
                        args.append((C.c_float * 16).from_buffer_copy(mu.mem_read(x, 64)))
                    elif kind == "D":
                        args.append((C.c_uint * words[0]).from_buffer_copy(mu.mem_read(x, 4 * words[0])))
                    elif kind == "O":
                        buf = (C.c_uint * (words[2] * words[3] if name == "glReadPixels" else words[0]))()
                        args.append(buf)
                        outputs.append((x, buf))
                    else:
                        length = (
                            words[3] * words[4] * (2 if words[7] in (0x8363, 0x8034) else 4)
                            if name == "glTexImage2D"
                            else words[4] * words[5] * (2 if words[7] == 0x8363 else 4)
                            if name == "glTexSubImage2D"
                            else words[2]
                            if name == "glBufferSubData"
                            else words[1]
                        )
                        args.append(C.c_char_p(bytes(mu.mem_read(x, length))) if x else None)
                fn = getattr(api, "glOrtho" if name == "glOrthof" else name)
                if (
                    name == "glTexImage2D"
                    and self.pot_only
                    and any(n & (n - 1) for n in (words[3], words[4]))
                ):
                    self.pending_error = 0x501
                    result = 0
                elif name == "glGetError" and self.pending_error:
                    result, self.pending_error = self.pending_error, 0
                else:
                    result = fn(*args)
                for dest, buf in outputs:
                    mu.mem_write(dest, bytes(buf))
                self.calls[name] += 1
                if name == "glGetError":
                    mu.reg_write(UC_ARM_REG_R0, result)
                mu.reg_write(UC_ARM_REG_PC, mu.reg_read(UC_ARM_REG_LR))

            machine.u.hook_add(UC_HOOK_CODE, hook, begin=addr, end=addr)

    def open_view(self):
        """Replacing the NanoApps GL view also replaces its driver-owned objects."""
        api = self.api
        if self.ctx is not None:
            api.CGLSetCurrentContext(None)
            api.CGLReleaseContext(self.ctx)
        self.pending_error = 0
        attrs = (C.c_int * 2)(73, 0)
        fmt = C.c_void_p()
        count = C.c_int()
        self.ctx = C.c_void_p()
        assert api.CGLChoosePixelFormat(attrs, C.byref(fmt), C.byref(count)) == 0 and count.value
        assert api.CGLCreateContext(fmt, None, C.byref(self.ctx)) == 0
        api.CGLReleasePixelFormat(fmt)
        assert api.CGLSetCurrentContext(self.ctx) == 0
        fb, rb = C.c_uint(), C.c_uint()
        api.glGenFramebuffersEXT(1, C.byref(fb))
        api.glBindFramebufferEXT(0x8D40, fb)
        api.glGenRenderbuffersEXT(1, C.byref(rb))
        api.glBindRenderbufferEXT(0x8D41, rb)
        api.glRenderbufferStorageEXT(0x8D41, 0x8058, 240, 432)
        api.glFramebufferRenderbufferEXT(0x8D40, 0x8CE0, 0x8D41, rb)
        assert api.glCheckFramebufferStatusEXT(0x8D40) == 0x8CD5
        api.glGetString.restype = C.c_char_p
        self.renderer = api.glGetString(0x1F01).decode()

    def rgb(self, wide):
        assert self.api.glGetError() == 0, "GL driver rejected a drawing command"
        raw = C.create_string_buffer(240 * 432 * 4)
        self.api.glReadPixels(0, 0, 240, 432, 0x1908, 0x1401, raw)
        frame = Image.frombytes("RGBA", (240, 432), raw.raw).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
        if wide:
            frame = frame.transpose(Image.Transpose.ROTATE_90)
        return frame.convert("RGB").tobytes(), frame.width, frame.height
