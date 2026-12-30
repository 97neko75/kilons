"""Exercise the desktop's native Wayland transport over the hosted socket shim."""
import os
import secrets
import socket
import struct
import time


def check_keymap(path):
    """Validate the generated keymap with libxkbcommon when available."""
    import ctypes as c
    import ctypes.util
    library = ctypes.util.find_library("xkbcommon")
    if not library:
        return
    lib = c.CDLL(library)
    ptr = c.c_void_p
    lib.xkb_context_new.argtypes = [c.c_int]
    lib.xkb_context_new.restype = ptr
    lib.xkb_keymap_new_from_string.argtypes = [ptr, c.c_char_p, c.c_int, c.c_int]
    lib.xkb_keymap_new_from_string.restype = ptr
    lib.xkb_keymap_unref.argtypes = [ptr]
    lib.xkb_context_unref.argtypes = [ptr]
    context = lib.xkb_context_new(0)
    assert context
    keymap = lib.xkb_keymap_new_from_string(context, open(path, "rb").read(), 1, 0)
    try:
        assert keymap, "invalid XKB keymap"
    finally:
        if keymap:
            lib.xkb_keymap_unref(keymap)
        lib.xkb_context_unref(context)


def exercise_libwayland(port):
    """Check registry and surface creation with the system libwayland client."""
    import ctypes as c
    import ctypes.util
    library = ctypes.util.find_library("wayland-client")
    if not library:
        print("libwayland-client unavailable, interoperability check skipped")
        return
    lib = c.CDLL(library)

    class Interface(c.Structure):
        _fields_ = [("name", c.c_char_p), ("version", c.c_int),
                    ("method_count", c.c_int), ("methods", c.c_void_p),
                    ("event_count", c.c_int), ("events", c.c_void_p)]

    registry_if = Interface.in_dll(lib, "wl_registry_interface")
    compositor_if = Interface.in_dll(lib, "wl_compositor_interface")
    surface_if = Interface.in_dll(lib, "wl_surface_interface")
    ptr = c.c_void_p
    lib.wl_display_connect_to_fd.argtypes = [c.c_int]
    lib.wl_display_connect_to_fd.restype = ptr
    lib.wl_display_roundtrip.argtypes = [ptr]
    lib.wl_display_roundtrip.restype = c.c_int
    lib.wl_display_disconnect.argtypes = [ptr]
    lib.wl_proxy_get_version.argtypes = [ptr]
    lib.wl_proxy_get_version.restype = c.c_uint
    lib.wl_proxy_marshal_flags.argtypes = [ptr, c.c_uint, ptr, c.c_uint, c.c_uint]
    lib.wl_proxy_marshal_flags.restype = ptr
    lib.wl_proxy_add_listener.argtypes = [ptr, ptr, ptr]
    lib.wl_proxy_add_listener.restype = c.c_int
    lib.wl_proxy_destroy.argtypes = [ptr]
    sock = socket.create_connection(("127.0.0.1", port), timeout=5)
    sock.settimeout(None)
    display = lib.wl_display_connect_to_fd(sock.detach())
    assert display
    globals_ = {}
    global_cb = c.CFUNCTYPE(None, ptr, ptr, c.c_uint, c.c_char_p, c.c_uint)
    remove_cb = c.CFUNCTYPE(None, ptr, ptr, c.c_uint)

    @global_cb
    def on_global(data, registry, name, interface, version):
        globals_[interface.decode()] = (name, version)

    @remove_cb
    def on_remove(data, registry, name):
        pass

    callbacks = (ptr * 2)(c.cast(on_global, ptr), c.cast(on_remove, ptr))
    try:
        registry = lib.wl_proxy_marshal_flags(display, 1, c.byref(registry_if), 1, 0, ptr())
        assert registry and lib.wl_proxy_add_listener(registry, callbacks, None) == 0
        assert lib.wl_display_roundtrip(display) >= 0
        name, version = globals_["wl_compositor"]
        version = min(version, 4)
        compositor = lib.wl_proxy_marshal_flags(registry, 0, c.byref(compositor_if), version, 0,
                                                c.c_uint(name), c.c_char_p(b"wl_compositor"),
                                                c.c_uint(version), ptr())
        assert compositor
        surface = lib.wl_proxy_marshal_flags(compositor, 0, c.byref(surface_if), version, 0, ptr())
        assert surface and lib.wl_display_roundtrip(display) >= 0
        lib.wl_proxy_marshal_flags(surface, 0, None, version, 1)
        lib.wl_proxy_destroy(compositor)
        lib.wl_proxy_destroy(registry)
        assert lib.wl_display_roundtrip(display) >= 0
        print("System libwayland registry / surface interoperability PASS")
    finally:
        lib.wl_display_disconnect(display)


def word(*values):
    return struct.pack("<" + "I" * len(values), *values)


def string(value):
    data = value.encode() + b"\0"
    return word(len(data)) + data + b"\0" * (-len(data) % 4)


def read_string(data, offset=0):
    size = struct.unpack_from("<I", data, offset)[0]
    assert size and data[offset + 4 + size - 1] == 0
    return data[offset + 4:offset + 3 + size].decode(), offset + 4 + ((size + 3) & ~3)


class Client:
    def __init__(self, port):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.buf = b""
        self.events = []

    def send(self, obj, op, payload=b""):
        self.sock.sendall(word(obj, ((len(payload) + 8) << 16) | op) + payload)

    def event(self, obj, op):
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            for i, (ident, opcode, data) in enumerate(self.events):
                if ident == 1 and opcode == 0:
                    raise AssertionError(f"Wayland protocol error {data!r}")
                if (ident, opcode) == (obj, op):
                    self.events.pop(i)
                    return data
            self.sock.settimeout(max(.1, deadline - time.monotonic()))
            chunk = self.sock.recv(65536)
            assert chunk, "Wayland connection closed"
            self.buf += chunk
            while len(self.buf) >= 8:
                ident, header = struct.unpack_from("<II", self.buf)
                length, opcode = header >> 16, header & 65535
                assert length >= 8 and length % 4 == 0
                if len(self.buf) < length:
                    break
                self.events.append((ident, opcode, self.buf[8:length]))
                self.buf = self.buf[length:]
        raise AssertionError(f"Missing Wayland event {obj}:{op}")


def exercise_wayland(port, framebuffer, key, input_event, pointer):
    exercise_libwayland(port)
    malformed = Client(port)
    try:
        malformed.sock.sendall(word(1, 4 << 16))
        try:
            malformed.event(1, 0)
        except AssertionError as error:
            assert "Wayland protocol error" in str(error)
        else:
            raise AssertionError("invalid Wayland message accepted")
    finally:
        malformed.sock.close()
    client = Client(port)
    path = "/tmp/kilons-wl-" + secrets.token_hex(3)
    fd = os.open(path, os.O_RDWR | os.O_CREAT | os.O_EXCL, 0o600)
    try:
        client.send(1, 1, word(2))
        globals_ = {}
        for _ in range(8):
            data = client.event(2, 0)
            name = struct.unpack_from("<I", data)[0]
            iface, offset = read_string(data, 4)
            version = struct.unpack_from("<I", data, offset)[0]
            globals_[iface] = (name, version)

        def bind(iface, ident, version):
            name, maximum = globals_[iface]
            assert version <= maximum
            client.send(2, 0, word(name) + string(iface) + word(version, ident))

        bind("wl_compositor", 3, 4)
        bind("wl_shm", 4, 1)
        bind("xdg_wm_base", 5, 1)
        bind("kilons_fd_manager_v1", 6, 1)
        bind("wl_seat", 13, 5)
        client.send(3, 0, word(8))       # create_surface
        client.send(5, 2, word(7, 8))    # get_xdg_surface
        client.send(7, 1, word(9))      # get_toplevel
        client.send(9, 2, string("Wayland test"))
        client.send(8, 6)                # initial commit
        serial = struct.unpack("<I", client.event(7, 0))[0]
        client.send(7, 4, word(serial))

        width, height = 80, 50
        pixel = word(0xFF36A5E2)
        os.write(fd, pixel * (width * height))
        client.send(6, 0, string(path))
        client.send(4, 0, word(10, width * height * 4))
        client.send(10, 0, word(11, 0, width, height, width * 4, 1))
        client.send(8, 1, word(11, 0, 0))
        client.send(8, 3, word(12))     # frame callback
        client.send(8, 6)
        client.event(11, 0)             # buffer release
        client.event(12, 0)             # presentation
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            data = framebuffer.read_bytes()
            pos = data.find(bytes((0xE2, 0xA5, 0x36, 0)))
            if pos >= 0 and pos % 4 == 0:
                break
            time.sleep(.04)
        else:
            raise AssertionError("Wayland pixels were not presented")

        client.send(13, 1, word(14))     # get_keyboard
        keymap_path, _ = read_string(client.event(6, 0))
        assert os.path.isfile(keymap_path)
        check_keymap(keymap_path)
        client.event(14, 0)             # keymap
        key(30, 1)
        key(30, 0)
        data = client.event(14, 3)
        assert struct.unpack("<IIII", data)[2:] == (30, 1)
        data = client.event(14, 3)
        assert struct.unpack("<IIII", data)[2:] == (30, 0)
        client.send(13, 0, word(15))     # get_pointer
        target_x, target_y = (pos // 4) % 640 + 10, (pos // 4) // 640 + 10
        input_event(2, 0, target_x - pointer[0])
        input_event(2, 1, target_y - pointer[1])
        enter = client.event(15, 0)
        assert struct.unpack_from("<I", enter, 4)[0] == 8
        input_event(1, 0x110, 1)
        input_event(1, 0x110, 0)
        assert struct.unpack("<IIII", client.event(15, 3))[2:] == (0x110, 1)
        assert struct.unpack("<IIII", client.event(15, 3))[2:] == (0x110, 0)
        print("Wayland desktop / shared buffer / frame / keyboard integration PASS")
    finally:
        client.sock.close()
        os.close(fd)
        os.unlink(path)
