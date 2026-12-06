"""Play ARM NanoApp PCM using SDL's queued audio API on the simulator host."""
import ctypes as C
import ctypes.util
import os
from pathlib import Path

class Spec(C.Structure):
    _fields_=[('freq',C.c_int),('format',C.c_uint16),('channels',C.c_uint8),
              ('silence',C.c_uint8),('samples',C.c_uint16),('padding',C.c_uint16),
              ('size',C.c_uint32),('callback',C.c_void_p),('userdata',C.c_void_p)]

class Speaker:
    def __init__(self):
        library=os.environ.get('NANO_SDL2') or ctypes.util.find_library('SDL2')
        if not library:
            library=next((p for p in ['/opt/homebrew/lib/libSDL2.dylib','/usr/local/lib/libSDL2.dylib'] if Path(p).is_file()),None)
        if not library:
            raise RuntimeError('SDL2 is required for live simulator playback')
        self.lib=C.CDLL(library)
        for name,restype,args in [
            ('SDL_InitSubSystem',C.c_int,[C.c_uint32]),('SDL_QuitSubSystem',None,[C.c_uint32]),
            ('SDL_GetError',C.c_char_p,[]),('SDL_GetCurrentAudioDriver',C.c_char_p,[]),
            ('SDL_OpenAudioDevice',C.c_uint32,[C.c_char_p,C.c_int,C.POINTER(Spec),C.POINTER(Spec),C.c_int]),
            ('SDL_QueueAudio',C.c_int,[C.c_uint32,C.c_void_p,C.c_uint32]),
            ('SDL_GetQueuedAudioSize',C.c_uint32,[C.c_uint32]),('SDL_CloseAudioDevice',None,[C.c_uint32]),
            ('SDL_PauseAudioDevice',None,[C.c_uint32,C.c_int])]:
            fn=getattr(self.lib,name);fn.argtypes=args;fn.restype=restype
        if self.lib.SDL_InitSubSystem(0x10):self.fail()
        self.device=0;self.rate=0;self.frames=0;self.empty_before_batch=0;self.overflow_frames=0;self.started=False
        self.driver=self.lib.SDL_GetCurrentAudioDriver().decode()
    def fail(self):raise RuntimeError(self.lib.SDL_GetError().decode(errors='replace'))
    def write(self,raw,rate):
        if not self.device:
            req=Spec(freq=rate,format=0x8010,channels=2,samples=512)
            got=Spec()
            self.device=self.lib.SDL_OpenAudioDevice(None,0,C.byref(req),C.byref(got),0)
            if not self.device:self.fail()
            if (got.freq,got.channels,got.format)!=(rate,2,0x8010):raise RuntimeError('Unsupported PCM format')
            self.rate=rate
        if self.rate!=rate:raise RuntimeError('Sample rate changed during playback')
        queued=self.lib.SDL_GetQueuedAudioSize(self.device)
        if self.started and not queued:self.empty_before_batch+=1
        if queued+len(raw)>rate*4//4:
            self.overflow_frames+=len(raw)//4
            return
        if self.lib.SDL_QueueAudio(self.device,raw,len(raw)):self.fail()
        self.frames+=len(raw)//4
        if not self.started and queued+len(raw)>=rate*4//20:
            self.lib.SDL_PauseAudioDevice(self.device,0);self.started=True
    def close(self):
        if self.device:self.lib.SDL_CloseAudioDevice(self.device)
        self.lib.SDL_QuitSubSystem(0x10)
