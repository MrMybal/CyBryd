// CyBryd - python/PythonCompiler.cpp
// Python source to .pyc, the .pyc format, and the diagnostics of Python exceptions.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "PythonCommon.h"

#include <marshal.h>

#include <cstring>

namespace cybryd::python {
namespace detail {
namespace {

constexpr usize kPycHeaderSize = 16; // magic, flags, mtime (or hash), source size (PEP 552)

void putLe32(std::byte* out, u32 v) noexcept {
    for (int i = 0; i < 4; ++i) {
        out[i] = static_cast<std::byte>((v >> (8 * i)) & 0xFFu);
    }
}

u32 magicNumber() noexcept { return static_cast<u32>(PyImport_GetMagicNumber()); }

} // namespace

std::optional<std::string_view> utf8(PyObject* text) noexcept {
    if (text == nullptr || !PyUnicode_Check(text)) {
        return std::nullopt;
    }
    Py_ssize_t size = 0;
    const char* s = PyUnicode_AsUTF8AndSize(text, &size);
    if (s == nullptr) {
        PyErr_Clear();
        return std::nullopt;
    }
    return std::string_view(s, static_cast<usize>(size));
}

PyObject* compileSource(std::string_view source, const std::string& path) {
    const std::string text(source); // NUL-terminated
    return Py_CompileStringExFlags(text.c_str(), path.c_str(), Py_file_input, nullptr, /*optimize=*/0);
}

PyObject* loadPyc(cysokl::ByteSpan bytes, const std::string& path) {
    if (bytes.size() < kPycHeaderSize) {
        PyErr_Format(PyExc_ValueError, "%s: not a .pyc (too short)", path.c_str());
        return nullptr;
    }
    std::byte magic[4];
    putLe32(magic, magicNumber());
    if (std::memcmp(bytes.data(), magic, 4) != 0) {
        PyErr_Format(PyExc_ImportError, "%s: the .pyc was written by another CPython version (this one is %s)",
                     path.c_str(), Py_GetVersion());
        return nullptr;
    }
    PyObject* code = PyMarshal_ReadObjectFromString(reinterpret_cast<const char*>(bytes.data()) + kPycHeaderSize,
                                                    static_cast<Py_ssize_t>(bytes.size() - kPycHeaderSize));
    if (code == nullptr) {
        return nullptr;
    }
    if (!PyCode_Check(code)) {
        Py_DECREF(code);
        PyErr_Format(PyExc_ValueError, "%s: the .pyc does not hold a code object", path.c_str());
        return nullptr;
    }
    return code;
}

std::vector<std::byte> dumpPyc(PyObject* code) {
    Ref data(PyMarshal_WriteObjectToString(code, Py_MARSHAL_VERSION));
    if (!data) {
        return {};
    }
    char* raw = nullptr;
    Py_ssize_t size = 0;
    if (PyBytes_AsStringAndSize(data.get(), &raw, &size) != 0) {
        return {};
    }
    std::vector<std::byte> out(kPycHeaderSize + static_cast<usize>(size));
    putLe32(out.data(), magicNumber());
    // flags 0 (timestamp-based, never checked: no source file), mtime 0, source size 0.
    std::memcpy(out.data() + kPycHeaderSize, raw, static_cast<usize>(size));
    return out;
}

bool pendingSyntaxError() noexcept { return PyErr_ExceptionMatches(PyExc_SyntaxError) != 0; }

cysigyr::ScriptDiagnostic takeDiagnostic(std::string_view path, std::string_view code) {
    cysigyr::ScriptDiagnostic d{};
    d.severity = cysigyr::ScriptDiagnosticSeverity::Error;
    d.runtimeName = std::string(kRuntimeName);
    d.virtualPath = std::string(path);
    d.code = std::string(code);
    d.message = "Python error";
#if PY_VERSION_HEX >= 0x030C0000
    Ref valueRef(PyErr_GetRaisedException()); // normalized, with its traceback
    PyObject* value = valueRef.get();
    if (value == nullptr) {
        return d;
    }
#else
    PyObject* type = nullptr;
    PyObject* value = nullptr;
    PyObject* tb = nullptr;
    PyErr_Fetch(&type, &value, &tb);
    if (type == nullptr) {
        return d;
    }
    PyErr_NormalizeException(&type, &value, &tb);
    Ref typeRef(type);
    Ref valueRef(value);
    Ref tbRef(tb);
    if (value != nullptr && tb != nullptr) {
        (void)PyException_SetTraceback(value, tb);
    }
#endif
    // cyngine._error_info(exc, path) -> (message, line)
    Ref module(PyImport_ImportModule("cyngine"));
    Ref info;
    if (module && value != nullptr) {
        Ref pathText(PyUnicode_FromStringAndSize(path.data(), static_cast<Py_ssize_t>(path.size())));
        if (pathText) {
            info = Ref(PyObject_CallMethod(module.get(), "_error_info", "OO", value, pathText.get()));
        }
    }
    if (info && PyTuple_Check(info.get()) && PyTuple_GET_SIZE(info.get()) == 2) {
        if (const auto text = utf8(PyTuple_GET_ITEM(info.get(), 0))) {
            d.message = std::string(*text);
        }
        const long line = PyLong_AsLong(PyTuple_GET_ITEM(info.get(), 1));
        if (line > 0) {
            d.line = static_cast<u32>(line);
            d.column = 1;
        }
    } else if (value != nullptr) {
        Ref text(PyObject_Str(value));
        if (const auto s = utf8(text.get())) {
            d.message = std::string(*s);
        }
    }
    PyErr_Clear(); // whatever _error_info itself raised
    return d;
}

} // namespace detail

namespace {

class PythonCompiler final : public IScriptCompiler {
public:
    explicit PythonCompiler(PythonRuntimeOptions options) : options_(std::move(options)) {}

    [[nodiscard]] CompilerCapabilities capabilities() const noexcept override {
        return CompilerCapabilities::InProcess | CompilerCapabilities::DebugInfo;
    }

    [[nodiscard]] Result<CompileOutput> compile(const CompileInput& input) override {
        CY_TRY(detail::ensureInterpreter(options_));
        detail::Gil gil;
        CompileOutput out{};
        out.kind = cysigyr::ScriptSourceKind::PrecompiledBytecode;
        const std::string path(input.virtualPath);
        detail::Ref code(detail::compileSource(
            std::string_view(reinterpret_cast<const char*>(input.source.data()), input.source.size()), path));
        if (!code) {
            out.diagnostics.push_back(detail::takeDiagnostic(path, "python:syntax"));
            return out;
        }
        out.artifact = detail::dumpPyc(code.get());
        if (out.artifact.empty()) {
            PyErr_Clear();
            return Status(ErrorCode::Internal, "CPython could not write the .pyc");
        }
        return out;
    }

private:
    PythonRuntimeOptions options_;
};

} // namespace

std::unique_ptr<IScriptCompiler> createPythonCompiler(const PythonRuntimeOptions& options) {
    return std::make_unique<PythonCompiler>(options);
}

std::string pythonVersion() {
    const std::string_view full = Py_GetVersion(); // "3.11.4 (tags/v3.11.4:...) [MSC ...]"
    return std::string(full.substr(0, full.find(' ')));
}

} // namespace cybryd::python
