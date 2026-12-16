// CyBryd - python/PythonCommon.h (internal)
// What the Python runtime's sources share: Python.h, the interpreter's start, the GIL guard, the .pyc format and
// the diagnostics of Python exceptions.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/python/PythonRuntime.h"

#include <cysigyr/core/Config.h>

#if !CYSIGYR_WITH_EDITOR_META
#error "The Python runtime is an editor runtime: never built with a CySigyr without editor metadata (shipping)"
#endif

// Python.h asks for the debug CPython (python3XY_d.lib) when _DEBUG is set: CyBryd's debug builds use the release
// one, as every CPython install provides it.
#define PY_SSIZE_T_CLEAN
#if defined(_MSC_VER) && defined(_DEBUG)
#undef _DEBUG
#include <Python.h>
#define _DEBUG 1
#else
#include <Python.h>
#endif

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cybryd::python::detail {

/// Starts CPython once per process (or adopts the one the host runs), then runs the cyngine module. Thread-safe;
/// the GIL is not held when it returns. Later calls return the first result.
[[nodiscard]] Status ensureInterpreter(const PythonRuntimeOptions& options);

/// Why CPython did not start, as CPython said it (empty when it started or was not tried). Static storage.
[[nodiscard]] const char* startDetail() noexcept;

/// Holds the GIL for its scope (reentrant).
class Gil {
public:
    Gil() noexcept : state_(PyGILState_Ensure()) {}
    ~Gil() { PyGILState_Release(state_); }
    Gil(const Gil&) = delete;
    Gil& operator=(const Gil&) = delete;

private:
    PyGILState_STATE state_;
};

/// A strong reference, released at the end of its scope (the GIL must be held then).
class Ref {
public:
    Ref() noexcept = default;
    explicit Ref(PyObject* owned) noexcept : p_(owned) {}
    Ref(Ref&& other) noexcept : p_(other.p_) { other.p_ = nullptr; }
    Ref& operator=(Ref&& other) noexcept {
        if (this != &other) {
            Py_XDECREF(p_);
            p_ = other.p_;
            other.p_ = nullptr;
        }
        return *this;
    }
    ~Ref() { Py_XDECREF(p_); }
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;

    [[nodiscard]] PyObject* get() const noexcept { return p_; }
    [[nodiscard]] PyObject* release() noexcept {
        PyObject* p = p_;
        p_ = nullptr;
        return p;
    }
    explicit operator bool() const noexcept { return p_ != nullptr; }

private:
    PyObject* p_ = nullptr;
};

/// The code object of a source (TextSource) or of a .pyc (PrecompiledBytecode); nullptr with a Python error set.
[[nodiscard]] PyObject* compileSource(std::string_view source, const std::string& path);
[[nodiscard]] PyObject* loadPyc(cysokl::ByteSpan bytes, const std::string& path);
/// The .pyc of a code object; empty with a Python error set.
[[nodiscard]] std::vector<std::byte> dumpPyc(PyObject* code);

/// The diagnostic of the pending Python exception (cleared), with the innermost line in `path`.
[[nodiscard]] cysigyr::ScriptDiagnostic takeDiagnostic(std::string_view path, std::string_view code);
/// Whether the pending exception is a SyntaxError (or a subclass).
[[nodiscard]] bool pendingSyntaxError() noexcept;

/// UTF-8 text of a str (nullopt for anything else, the error cleared).
[[nodiscard]] std::optional<std::string_view> utf8(PyObject* text) noexcept;

} // namespace cybryd::python::detail
