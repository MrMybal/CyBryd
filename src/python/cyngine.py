# CyBryd - python/cyngine.py
# The `cyngine` module of the Python runtime, embedded in CyBryd::Python (cmake/CyBrydPython.cmake) and run once
# per process when CPython starts. The C++ side is the `_cyngine` module (PythonRuntime.cpp).
#
# Copyright (c) 2026 MrMybal CyberAlien - MIT License
"""The CyBryd API of Python scripts.

The types and enums of the script's API profile are attributes of this module, resolved when used:

    import cyngine

    counter = cyngine.Counter()            # or cyngine.Counter.new()
    counter.add(5, times=2)                # methods take keyword arguments by parameter name
    counter.changed.connect(print)         # signals: connect(fn) -> id, disconnect(id)
    cyngine.Math.add(40, 2)                # static methods and namespaces
    body.mode = cyngine.Mode.Run           # enums are IntEnum classes
    body.position = cyngine.Vec3(1, 2, 3)  # math values are immutable tuples

Names outside the profile raise AttributeError; members outside it raise cyngine.AccessError (an
AttributeError); a C++ call that fails raises cyngine.Error, whose `code` names the CyBryd status.

C++ objects are cyngine.Object instances: one Python object per C++ object, which keeps it alive while scripts
hold it (an object the engine owns may still be destroyed; using it then raises cyngine.Error).

The profile is the one of the script that is running: the API is only reachable during a call from CyBryd (a
script load, an export, a callback), on that call's thread.
"""

import enum as _enum
import math as _math
import traceback as _traceback

import _cyngine as _c


class Error(RuntimeError):
    """A C++ call failed. `code` is the CyBryd status: "not_found", "invalid_argument", "invalid_state"..."""

    def __init__(self, message, code="internal"):
        super().__init__(message)
        self.code = code


class AccessError(AttributeError):
    """A member is not available to the script's profile (or does not exist: the two are not told apart)."""

    def __init__(self, message, code="permission_denied"):
        super().__init__(message)
        self.code = code


# --- C++ objects, types, methods, signals -------------------------------------------------------------------


def _is_dunder(name):
    return name.startswith("__") and name.endswith("__")


class Object:
    """A C++ object (see the module documentation). Attributes are its fields, methods and signals."""

    __slots__ = ("_cy_runtime", "_cy_bits", "__weakref__")

    def __new__(cls, *args, **kwargs):
        raise TypeError("C++ objects come from C++ or from a type: cyngine.Counter(), not cyngine.Object()")

    def __getattr__(self, name):
        if _is_dunder(name) or name.startswith("_cy_"):
            raise AttributeError(name)
        return _c.get(self, name)

    def __setattr__(self, name, value):
        _c.set(self, name, value)

    def __delattr__(self, name):
        raise AttributeError("the members of a C++ object cannot be deleted")

    def __dir__(self):
        return _c.members(self)

    def __repr__(self):
        return _c.describe(self)

    def __copy__(self):
        return self  # a reference: the same C++ object

    def __deepcopy__(self, memo):
        return self

    def __reduce_ex__(self, protocol):
        raise TypeError("C++ objects cannot be pickled")

    def __del__(self):
        _c.release(self)


class Type:
    """A C++ type or namespace of the profile: its static methods, and a constructor when scripts may build it."""

    __slots__ = ("_cy_id", "_cy_name")

    def __new__(cls, *args, **kwargs):
        raise TypeError("types come from the cyngine module: cyngine.Counter")

    def __getattr__(self, name):
        if _is_dunder(name) or name.startswith("_cy_"):
            raise AttributeError(name)
        return _c.type_member(self, name)

    def __setattr__(self, name, value):
        raise AttributeError("C++ types are read-only")

    def __call__(self):
        return _c.construct(self)

    def new(self):
        """A new object of this type, owned by the script (released when the script lets it go)."""
        return _c.construct(self)

    def __dir__(self):
        return _c.type_members(self)

    def __eq__(self, other):
        return isinstance(other, Type) and other._cy_id == self._cy_id

    def __hash__(self):
        return hash(self._cy_id)

    def __repr__(self):
        return "<cyngine type " + self._cy_name + ">"

    def __reduce_ex__(self, protocol):
        raise TypeError("C++ types cannot be pickled")


class Method:
    """A C++ method bound to its object, or a static method of a type (`Type.method(obj, ...)` also calls an
    instance method). Positional and keyword arguments (by parameter name)."""

    __slots__ = ("_cy_owner", "_cy_name")

    def __init__(self, owner, name):
        self._cy_owner = owner
        self._cy_name = name

    def __call__(self, *args, **kwargs):
        return _c.invoke(self._cy_owner, self._cy_name, args, kwargs)

    def __repr__(self):
        return "<cyngine method " + self._cy_name + " of " + repr(self._cy_owner) + ">"


class Signal:
    """A C++ signal of an object. connect(fn) returns the connection id; the connection ends with
    disconnect(id) or when the script is unloaded."""

    __slots__ = ("_cy_object", "_cy_name")

    def __init__(self, obj, name):
        self._cy_object = obj
        self._cy_name = name

    def connect(self, fn):
        return _c.connect(self._cy_object, self._cy_name, fn)

    def disconnect(self, connection):
        _c.disconnect(self._cy_object, self._cy_name, connection)

    def __repr__(self):
        return "<cyngine signal " + self._cy_name + " of " + repr(self._cy_object) + ">"


class NativeFunction:
    """A C++ function handed to the script (a callable value)."""

    __slots__ = ("_cy_fn",)

    def __new__(cls, *args, **kwargs):
        raise TypeError("C++ functions come from C++")

    def __call__(self, *args):
        return _c.call_native(self, args)

    def __repr__(self):
        return "<cyngine native function>"

    def __reduce_ex__(self, protocol):
        raise TypeError("C++ functions cannot be pickled")


def _make_enum(name, entries):
    return _enum.IntEnum(name, entries, module=__name__)


# --- Math values ----------------------------------------------------------------------------------------------


class _Vector(tuple):
    """Immutable float components; + - between values of one type, * / by a number or component-wise."""

    __slots__ = ()
    _size = 0

    def __new__(cls, *components):
        if not components:
            components = (0.0,) * cls._size
        if len(components) != cls._size:
            raise TypeError(cls.__name__ + " takes " + str(cls._size) + " components")
        return tuple.__new__(cls, (float(c) for c in components))

    def __getnewargs__(self):
        return tuple(self)

    def _make(self, values):
        return tuple.__new__(type(self), values)

    def _same(self, other):
        if type(other) is not type(self):
            raise TypeError("expected a " + type(self).__name__ + ", got " + type(other).__name__)

    def __add__(self, other):
        self._same(other)
        return self._make(a + b for a, b in zip(self, other))

    def __sub__(self, other):
        self._same(other)
        return self._make(a - b for a, b in zip(self, other))

    def __mul__(self, other):
        if isinstance(other, (int, float)) and not isinstance(other, bool):
            return self._make(a * other for a in self)
        if type(other) is type(self):
            return self._make(a * b for a, b in zip(self, other))
        return NotImplemented

    def __rmul__(self, other):
        if isinstance(other, (int, float)) and not isinstance(other, bool):
            return self._make(a * other for a in self)
        return NotImplemented

    def __truediv__(self, other):
        if isinstance(other, (int, float)) and not isinstance(other, bool):
            return self._make(a / other for a in self)
        if type(other) is type(self):
            return self._make(a / b for a, b in zip(self, other))
        return NotImplemented

    def __neg__(self):
        return self._make(-a for a in self)

    def __pos__(self):
        return self

    def dot(self, other):
        self._same(other)
        return sum(a * b for a, b in zip(self, other))

    def length_squared(self):
        return sum(a * a for a in self)

    def length(self):
        return _math.sqrt(self.length_squared())

    def normalized(self):
        n = self.length()
        return self._make(a / n for a in self) if n > 0.0 else self

    def __repr__(self):
        return type(self).__name__ + "(" + ", ".join(repr(a) for a in self) + ")"


def _component(i, doc):
    return property(lambda self: tuple.__getitem__(self, i), doc=doc)


class Vec2(_Vector):
    """cysigyr::Vec2f (f32 components on the C++ side)."""

    __slots__ = ()
    _size = 2
    x = _component(0, "x")
    y = _component(1, "y")


class Vec3(_Vector):
    """cysigyr::Vec3f (f32 components on the C++ side)."""

    __slots__ = ()
    _size = 3
    x = _component(0, "x")
    y = _component(1, "y")
    z = _component(2, "z")

    def cross(self, other):
        self._same(other)
        return self._make((self[1] * other[2] - self[2] * other[1], self[2] * other[0] - self[0] * other[2],
                           self[0] * other[1] - self[1] * other[0]))


class Vec4(_Vector):
    """cysigyr::Vec4f (f32 components on the C++ side)."""

    __slots__ = ()
    _size = 4
    x = _component(0, "x")
    y = _component(1, "y")
    z = _component(2, "z")
    w = _component(3, "w")


class DVec3(_Vector):
    """cysigyr::DVec3: f64 components (world positions)."""

    __slots__ = ()
    _size = 3
    x = _component(0, "x")
    y = _component(1, "y")
    z = _component(2, "z")

    def cross(self, other):
        return DVec3(*Vec3.cross(self, other))

    def to_vector(self):
        """The Vec3 (f32) of this position."""
        return Vec3(*self)

    @classmethod
    def from_vector(cls, v):
        return cls(*v)


class Quat(tuple):
    """cysigyr::Quatf, (x, y, z, w). q * q composes, q * Vec3 rotates."""

    __slots__ = ()
    x = _component(0, "x")
    y = _component(1, "y")
    z = _component(2, "z")
    w = _component(3, "w")

    def __new__(cls, x=0.0, y=0.0, z=0.0, w=1.0):
        return tuple.__new__(cls, (float(x), float(y), float(z), float(w)))

    def __getnewargs__(self):
        return tuple(self)

    @classmethod
    def identity(cls):
        return cls(0.0, 0.0, 0.0, 1.0)

    @classmethod
    def from_axis_angle(cls, axis, radians):
        n = _math.sqrt(sum(a * a for a in axis))
        if n == 0.0:
            return cls.identity()
        s = _math.sin(radians * 0.5) / n
        return cls(axis[0] * s, axis[1] * s, axis[2] * s, _math.cos(radians * 0.5))

    def __mul__(self, other):
        x1, y1, z1, w1 = self
        if isinstance(other, Quat):
            x2, y2, z2, w2 = other
            return Quat(w1 * x2 + x1 * w2 + y1 * z2 - z1 * y2, w1 * y2 - x1 * z2 + y1 * w2 + z1 * x2,
                        w1 * z2 + x1 * y2 - y1 * x2 + z1 * w2, w1 * w2 - x1 * x2 - y1 * y2 - z1 * z2)
        if isinstance(other, (Vec3, DVec3)):
            return self.rotate(other)
        return NotImplemented

    def conjugate(self):
        return Quat(-self[0], -self[1], -self[2], self[3])

    def length(self):
        return _math.sqrt(sum(a * a for a in self))

    def normalized(self):
        n = self.length()
        return Quat(*(a / n for a in self)) if n > 0.0 else Quat.identity()

    def rotate(self, v):
        x, y, z, w = self
        vx, vy, vz = v
        tx, ty, tz = 2.0 * (y * vz - z * vy), 2.0 * (z * vx - x * vz), 2.0 * (x * vy - y * vx)
        return type(v)(vx + w * tx + (y * tz - z * ty), vy + w * ty + (z * tx - x * tz),
                       vz + w * tz + (x * ty - y * tx))

    def __repr__(self):
        return "Quat(" + ", ".join(repr(a) for a in self) + ")"


# --- The module -----------------------------------------------------------------------------------------------


def profile():
    """The name of the API profile of the script that is running."""
    return _c.profile()


def __getattr__(name):
    if _is_dunder(name):
        raise AttributeError(name)
    return _c.resolve(name)


def __dir__():
    names = set(globals())
    try:
        names.update(_c.names())
    except Error:
        pass  # no script call on this thread: only the static names
    return sorted(n for n in names if not n.startswith("_"))


def _error_info(exc, path):
    """(message, line) of an exception that left a script: the line is the innermost one in `path`. The message
    is the exception, then its traceback when it went through frames."""
    line = 0
    if isinstance(exc, SyntaxError) and exc.filename == path:
        line = exc.lineno or 0
    tb = exc.__traceback__
    frames = 0
    while tb is not None:
        frames += 1
        if tb.tb_frame.f_code.co_filename == path:
            line = tb.tb_lineno
        tb = tb.tb_next
    only = _traceback.format_exception_only(type(exc), exc)
    summary = (only[-1] if isinstance(exc, SyntaxError) else only[0]).strip()
    if frames == 0:
        return summary, line
    text = "".join(_traceback.format_exception(type(exc), exc, exc.__traceback__)).rstrip()
    return summary + "\n" + text, line


_c._register(globals())
