// CyBryd - python/PythonStubs.cpp
// The `python.stubs` target: `cyngine.pyi`, the API a profile gives Python scripts, typed for editors (completion)
// and type checkers (mypy, pyright). It describes what scripts see, not how the module is built:
//
//   class Mode(IntEnum)               each exposed enum
//   class Counter(Object)             each exposed type (its exposed bases as Python bases)
//       def __init__(self) -> None    constructible types: cyngine.Counter() (and Counter.new())
//       value: int                    fields (read-only ones as properties)
//       def add(self, amount: int, times: int = ...) -> int
//       changed: Signal
//   class Math                        namespaces: static methods only
//
// Types: bool, int, float, str, the math values, enums, exposed types, callables (Callable[..., Any]); anything
// else is Any. Names that are not Python identifiers are left out (noted): `getattr(cyngine, name)` still reaches
// them. Does not need CPython.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/python/PythonRuntime.h"

#include "cybryd/core/ApiSurface.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cybryd::python {
namespace {

using cysigyr::TypeId;

constexpr std::string_view kTargetName = "python.stubs";

constexpr std::array<std::string_view, 35> kKeywords{
    "False", "None",   "True",    "and",      "as",       "assert", "async",  "await",    "break",
    "class", "continue", "def",   "del",      "elif",     "else",   "except", "finally",  "for",
    "from",  "global", "if",      "import",   "in",       "is",     "lambda", "nonlocal", "not",
    "or",    "pass",   "raise",   "return",   "try",      "while",  "with",   "yield",
};

/// Whether `name` can be written as a Python identifier (ASCII subset, no keyword).
bool isIdentifier(std::string_view name) {
    if (name.empty() || (name[0] >= '0' && name[0] <= '9')) {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    return std::find(kKeywords.begin(), kKeywords.end(), name) == kKeywords.end();
}

/// The static part of cyngine.pyi: what cyngine.py defines.
constexpr std::string_view kPrelude = R"PYI(from enum import IntEnum
from typing import Any, Callable, Iterable, TypeVar

_V = TypeVar("_V", bound="_Vector")

class Error(RuntimeError):
    code: str
    def __init__(self, message: str, code: str = ...) -> None: ...

class AccessError(AttributeError):
    code: str
    def __init__(self, message: str, code: str = ...) -> None: ...

class Object:
    """A C++ object: one Python object per C++ object."""

class Signal:
    def connect(self, fn: Callable[..., Any]) -> int: ...
    def disconnect(self, connection: int) -> None: ...

class NativeFunction:
    def __call__(self, *args: Any) -> Any: ...

class _Vector(tuple[float, ...]):
    def __add__(self: _V, other: _V) -> _V: ...  # type: ignore[override]
    def __sub__(self: _V, other: _V) -> _V: ...
    def __mul__(self: _V, other: float | _V) -> _V: ...  # type: ignore[override]
    def __rmul__(self: _V, other: float) -> _V: ...  # type: ignore[override]
    def __truediv__(self: _V, other: float | _V) -> _V: ...
    def __neg__(self: _V) -> _V: ...
    def __pos__(self: _V) -> _V: ...
    def dot(self: _V, other: _V) -> float: ...
    def length_squared(self) -> float: ...
    def length(self) -> float: ...
    def normalized(self: _V) -> _V: ...

class Vec2(_Vector):
    x: float
    y: float
    def __new__(cls, x: float = ..., y: float = ...) -> Vec2: ...

class Vec3(_Vector):
    x: float
    y: float
    z: float
    def __new__(cls, x: float = ..., y: float = ..., z: float = ...) -> Vec3: ...
    def cross(self, other: Vec3) -> Vec3: ...

class Vec4(_Vector):
    x: float
    y: float
    z: float
    w: float
    def __new__(cls, x: float = ..., y: float = ..., z: float = ..., w: float = ...) -> Vec4: ...

class DVec3(_Vector):
    x: float
    y: float
    z: float
    def __new__(cls, x: float = ..., y: float = ..., z: float = ...) -> DVec3: ...
    def cross(self, other: DVec3) -> DVec3: ...
    def to_vector(self) -> Vec3: ...
    @classmethod
    def from_vector(cls, v: Iterable[float]) -> DVec3: ...

class Quat(tuple[float, float, float, float]):
    x: float
    y: float
    z: float
    w: float
    def __new__(cls, x: float = ..., y: float = ..., z: float = ..., w: float = ...) -> Quat: ...
    @classmethod
    def identity(cls) -> Quat: ...
    @classmethod
    def from_axis_angle(cls, axis: Iterable[float], radians: float) -> Quat: ...
    def __mul__(self, other: Any) -> Any: ...  # type: ignore[override]
    def conjugate(self) -> Quat: ...
    def length(self) -> float: ...
    def normalized(self) -> Quat: ...
    def rotate(self, v: _V) -> _V: ...

def profile() -> str: ...
)PYI";

class Writer {
public:
    Writer(const ApiSurface& surface, const CodegenOptions& options) : surface_(surface), options_(options) {
        const auto add = [this](TypeId id, std::string_view py) { types_[id.value()] = std::string(py); };
        add(TypeId::of<void>(), "None");
        add(TypeId::of<bool>(), "bool");
        for (const TypeId id : {TypeId::of<i8>(), TypeId::of<i16>(), TypeId::of<i32>(), TypeId::of<i64>(),
                                TypeId::of<u8>(), TypeId::of<u16>(), TypeId::of<u32>(), TypeId::of<u64>()}) {
            add(id, "int");
        }
        add(TypeId::of<f32>(), "float");
        add(TypeId::of<f64>(), "float");
        for (const TypeId id : {TypeId::of<std::string>(), TypeId::of<std::string_view>(), TypeId::of<cysokl::Name>(),
                                TypeId::of<cysokl::String>()}) {
            add(id, "str");
        }
        add(TypeId::of<cysigyr::Vec2f>(), "Vec2");
        add(TypeId::of<cysigyr::Vec3f>(), "Vec3");
        add(TypeId::of<cysigyr::Vec4f>(), "Vec4");
        add(TypeId::of<cysigyr::Quatf>(), "Quat");
        add(TypeId::of<cysigyr::DVec3>(), "DVec3");
        for (const ExposedEnum& e : surface.enums()) {
            if (isIdentifier(e.scriptName)) {
                add(e.meta->id, e.scriptName);
            }
        }
        for (const ExposedType& t : surface.types()) {
            if (!t.isNamespace && isIdentifier(t.scriptName)) {
                add(t.typeId(), t.scriptName);
            }
        }
    }

    CodegenOutput run() {
        const std::string base = options_.name.empty() ? std::string("cyngine") : options_.name;
        out_ += "# CyBryd: the cyngine module for the profile \"" + surface_.profile().desc.name +
                "\". Generated: do not edit,\n# regenerate with `cybrydc codegen python.stubs`. Put it beside the "
                "scripts (or on the type checker's path).\n";
        out_ += kPrelude;
        for (const ExposedEnum& e : surface_.enums()) {
            enumeration(e);
        }
        std::vector<bool> written(surface_.types().size(), false);
        for (usize i = 0; i < surface_.types().size(); ++i) {
            type(i, written);
        }
        CodegenOutput out;
        out.files.push_back({base + ".pyi", std::move(out_)});
        out.notes = std::move(notes_);
        return out;
    }

private:
    void enumeration(const ExposedEnum& e) {
        if (!isIdentifier(e.scriptName)) {
            skip(e.scriptName, "the enum name is not a Python identifier");
            return;
        }
        out_ += "\nclass " + std::string(e.scriptName) + "(IntEnum):\n";
        std::unordered_set<std::string> seen;
        usize count = 0;
        for (const cysigyr::EnumEntry& entry : e.meta->entries) {
            const std::string name(entry.name);
            if (!isIdentifier(name) || !seen.insert(name).second) {
                continue;
            }
            out_ += "    " + name + " = " + std::to_string(entry.value) + "\n";
            ++count;
        }
        if (count == 0) {
            out_ += "    pass\n";
        }
    }

    std::string map(TypeId id, const cysigyr::CallableSignature* callable) const {
        if (callable != nullptr) {
            return "Callable[..., Any]";
        }
        const auto it = types_.find(id.value());
        return it != types_.end() ? it->second : std::string("Any");
    }

    /// Writes type `index` after its bases (Python bases come first).
    void type(usize index, std::vector<bool>& written) {
        if (written[index]) {
            return;
        }
        written[index] = true;
        const ExposedType& t = surface_.types()[index];
        std::vector<std::string> bases;
        for (const u32 b : t.bases) {
            if (b < surface_.types().size()) {
                type(b, written);
                const ExposedType& base = surface_.types()[b];
                if (!base.isNamespace && isIdentifier(base.scriptName)) {
                    bases.emplace_back(base.scriptName);
                }
            }
        }
        if (!isIdentifier(t.scriptName)) {
            skip(t.scriptName, "the type name is not a Python identifier");
            return;
        }
        const std::string name(t.scriptName);
        if (bases.empty() && !t.isNamespace) {
            bases.emplace_back("Object");
        }
        out_ += "\nclass " + name;
        if (!bases.empty()) {
            out_ += "(";
            for (usize i = 0; i < bases.size(); ++i) {
                out_ += (i != 0 ? ", " : "") + bases[i];
            }
            out_ += ")";
        }
        out_ += ":\n";
        const usize before = out_.size();
        if (t.isConstructible && !t.isNamespace) {
            out_ += "    def __init__(self) -> None: ...\n";
            out_ += "    @staticmethod\n    def new() -> " + name + ": ...\n";
        }
        if (!t.isNamespace) {
            for (const ExposedField& f : t.fields) {
                field(t, f);
            }
        }
        for (const ExposedMethod& m : t.methods) {
            method(t, m);
        }
        if (!t.isNamespace) {
            for (const ExposedSignal& s : t.signals) {
                if (isIdentifier(s.scriptName)) {
                    out_ += "    " + std::string(s.scriptName) + ": Signal\n";
                } else {
                    skipMember(t, s.scriptName);
                }
            }
        }
        if (out_.size() == before) {
            out_ += "    pass\n";
        }
    }

    void field(const ExposedType& t, const ExposedField& f) {
        if (!isIdentifier(f.scriptName)) {
            skipMember(t, f.scriptName);
            return;
        }
        const std::string name(f.scriptName);
        const std::string py = map(f.meta->typeId, nullptr);
        if (f.writable) {
            out_ += "    " + name + ": " + py + "\n";
        } else {
            out_ += "    @property\n    def " + name + "(self) -> " + py + ": ...\n";
        }
    }

    void method(const ExposedType& t, const ExposedMethod& m) {
        if (!isIdentifier(m.scriptName)) {
            skipMember(t, m.scriptName);
            return;
        }
        std::string params = m.isStatic ? "" : "self";
        usize index = 0;
        for (const cysigyr::ParamMeta& p : m.meta->params) {
            std::string pname = isIdentifier(p.name) && p.name != "self" ? p.name : "arg" + std::to_string(index);
            if (!params.empty()) {
                params += ", ";
            }
            params += pname + ": " + map(p.typeId, p.callable);
            if (p.hasDefault) {
                params += " = ...";
            }
            ++index;
        }
        const std::string result = m.meta->returnCallable != nullptr ? "NativeFunction" : map(m.meta->returnTypeId, nullptr);
        if (m.isStatic) {
            out_ += "    @staticmethod\n";
        }
        out_ += "    def " + std::string(m.scriptName) + "(" + params + ") -> " + result + ": ...\n";
    }

    void skipMember(const ExposedType& t, std::string_view member) {
        skip(std::string(t.scriptName) + "." + std::string(member), "the name is not a Python identifier");
    }

    void skip(std::string_view what, std::string_view why) {
        const std::string line = "skipped " + std::string(what) + ": " + std::string(why);
        out_ += "# " + line + " (getattr reaches it)\n";
        notes_.push_back(line);
    }

    const ApiSurface& surface_;
    const CodegenOptions& options_;
    std::unordered_map<u64, std::string> types_;
    std::string out_;
    std::vector<std::string> notes_;
};

class StubsTarget final : public ICodegenTarget {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return kTargetName; }
    [[nodiscard]] std::string_view description() const noexcept override {
        return "Python type stubs of a profile: cyngine.pyi (editor completion, type checkers)";
    }
    [[nodiscard]] Result<CodegenOutput> generate(const ApiSurface& surface, const CodegenOptions& options) const override {
        try {
            return Writer(surface, options).run();
        } catch (const std::bad_alloc&) {
            return Status(ErrorCode::OutOfMemory, "Out of memory while generating Python stubs");
        }
    }
};

} // namespace

const ICodegenTarget& pythonStubsTarget() noexcept {
    static const StubsTarget target;
    return target;
}

} // namespace cybryd::python
