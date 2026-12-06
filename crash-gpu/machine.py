"""Run the packaged C1 GL surface using the NanoApps ABI and macOS GL."""
from check import Machine
from gl_simulator import GLPanel

class NativeSurface(Machine):
    def __init__(self, *args, **kwargs):
        self.starting = True
        super().__init__(*args, **kwargs)
        self.panel = GLPanel(self)
        self.starting = False

    def running(self):
        return self.starting or super().running()

    def call(self, addr, *args):
        if not args and addr == getattr(self, "frame", None):
            args = (240, 432, self.now // 16743)
        return super().call(addr, *args)

    def rgb(self):
        return self.panel.rgb(self.wide)
