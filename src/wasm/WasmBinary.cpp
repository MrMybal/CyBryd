// CyBryd - wasm/WasmBinary.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "WasmBinary.h"
#include "WasmEngine.h"

#include <cstring>

namespace cybryd::wasm::detail {
namespace {

class Reader {
public:
    explicit Reader(cysokl::ByteSpan bytes) : bytes_(bytes) {}

    [[nodiscard]] bool done() const noexcept { return pos_ >= bytes_.size(); }
    [[nodiscard]] usize pos() const noexcept { return pos_; }
    [[nodiscard]] bool failed() const noexcept { return !error_.empty(); }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    void fail(std::string_view what) {
        if (error_.empty()) {
            error_ = std::string(what) + " at byte " + std::to_string(base_ + pos_);
        }
        pos_ = bytes_.size();
    }

    u8 byte() {
        if (pos_ >= bytes_.size()) {
            fail("unexpected end of the module");
            return 0;
        }
        return static_cast<u8>(bytes_[pos_++]);
    }

    u64 leb(unsigned maxBits) {
        u64 result = 0;
        unsigned shift = 0;
        for (;;) {
            const u8 b = byte();
            if (failed()) {
                return 0;
            }
            if (shift < 64) {
                result |= static_cast<u64>(b & 0x7Fu) << shift;
            }
            shift += 7;
            if ((b & 0x80u) == 0) {
                break;
            }
            if (shift >= maxBits + 7) {
                fail("integer too long");
                return 0;
            }
        }
        return result;
    }

    u32 u32v() { return static_cast<u32>(leb(32)); }

    std::string name() {
        const u32 len = u32v();
        if (failed() || len > bytes_.size() - pos_) {
            fail("name runs past the end");
            return {};
        }
        std::string s(reinterpret_cast<const char*>(bytes_.data() + pos_), len);
        pos_ += len;
        return s;
    }

    void skip(usize n) {
        if (n > bytes_.size() - pos_) {
            fail("section runs past the end");
            return;
        }
        pos_ += n;
    }

    /// A reader over the next `n` bytes; this one moves past them.
    Reader sub(usize n) {
        if (n > bytes_.size() - pos_) {
            fail("section runs past the end");
            return Reader(cysokl::ByteSpan{});
        }
        Reader r(cysokl::ByteSpan(bytes_.data() + pos_, n));
        r.base_ = base_ + pos_;
        pos_ += n;
        return r;
    }

private:
    cysokl::ByteSpan bytes_;
    usize pos_ = 0;
    usize base_ = 0;
    std::string error_;
};

ValType valType(Reader& r) {
    const u8 b = r.byte();
    switch (b) {
    case 0x7F: return ValType::I32;
    case 0x7E: return ValType::I64;
    case 0x7D: return ValType::F32;
    case 0x7C: return ValType::F64;
    case 0x7B: return ValType::V128;
    case 0x70: return ValType::FuncRef;
    case 0x6F: return ValType::ExternRef;
    case 0x63: // (ref null ht), (ref ht): a heap type follows (s33)
    case 0x64:
        (void)r.leb(33);
        return ValType::Other;
    default:
        if (b >= 0x69 && b <= 0x74) { // abstract heap types used as value types (GC proposal)
            return ValType::Other;
        }
        r.fail("unknown value type");
        return ValType::Other;
    }
}

void limits(Reader& r) {
    const u8 flags = r.byte();
    const unsigned bits = (flags & 0x04u) != 0 ? 64u : 32u;
    (void)r.leb(bits);
    if ((flags & 0x01u) != 0) {
        (void)r.leb(bits);
    }
}

struct Global {
    ValType type = ValType::Other;
    bool isMutable = false;
    i64 init = 0; ///< when it is an i32 constant
};

/// A defined global. Fails the reader on what it cannot read, which is no error of the module.
Global definedGlobal(Reader& r) {
    Global g;
    g.type = valType(r);
    g.isMutable = r.byte() == 1;
    for (bool first = true; !r.failed(); first = false) {
        switch (r.byte()) {
        case 0x0B: return g; // end
        case 0x41: {         // i32.const
            const u64 value = r.leb(32);
            g.init = first ? static_cast<i64>(value & 0xFFFFFFFFu) : 0;
            break;
        }
        case 0x42: (void)r.leb(64); break; // i64.const
        case 0x43: r.skip(4); break;       // f32.const
        case 0x44: r.skip(8); break;       // f64.const
        case 0x23:                         // global.get
        case 0xD2: (void)r.u32v(); break;  // ref.func
        case 0xD0: (void)r.leb(33); break; // ref.null
        default: r.fail("constant expression not understood"); break;
        }
    }
    return g;
}

/// The global named __stack_pointer in the name section, if it says.
std::optional<u32> stackPointerByName(Reader names) {
    while (!names.done()) {
        const u8 id = names.byte();
        Reader s = names.sub(names.u32v());
        if (id != 7) { // global names
            continue;
        }
        const u32 count = s.u32v();
        for (u32 i = 0; i < count && !s.failed(); ++i) {
            const u32 index = s.u32v();
            if (s.name().ends_with("__stack_pointer") && !s.failed()) { // AssemblyScript puts a path before it
                return index;
            }
        }
    }
    return std::nullopt;
}

std::optional<u32> findStackPointer(const std::vector<Global>& globals, const std::vector<WasmExport>& exports,
                                    std::optional<u32> named) {
    for (const WasmExport& e : exports) {
        if (e.kind == ExternKind::Global && e.name == "__stack_pointer") {
            named = e.index;
        }
    }
    const auto candidate = [&](u32 i) { return globals[i].isMutable && globals[i].type == ValType::I32; };
    if (named) {
        return *named < globals.size() && candidate(*named) ? named : std::nullopt;
    }
    std::optional<u32> only;
    for (u32 i = 0; i < globals.size(); ++i) {
        if (candidate(i) && globals[i].init != 0) {
            if (only) {
                return std::nullopt;
            }
            only = i;
        }
    }
    return only;
}

void writeLeb(std::vector<u8>& out, u32 value) {
    while (value >= 0x80u) {
        out.push_back(static_cast<u8>((value & 0x7Fu) | 0x80u));
        value >>= 7;
    }
    out.push_back(static_cast<u8>(value));
}

void writeExport(std::vector<u8>& out, std::string_view name, ExternKind kind, u32 index) {
    writeLeb(out, static_cast<u32>(name.size()));
    out.insert(out.end(), name.begin(), name.end());
    out.push_back(static_cast<u8>(kind));
    writeLeb(out, index);
}

Status malformed(const Reader& r, std::string& error) {
    error = "malformed WebAssembly module: " + r.error();
    return Status(ErrorCode::InvalidData, "Malformed WebAssembly module");
}

} // namespace

bool FuncType::isCallable() const noexcept {
    const auto numeric = [](ValType t) {
        return t == ValType::I32 || t == ValType::I64 || t == ValType::F32 || t == ValType::F64;
    };
    for (const ValType t : params) {
        if (!numeric(t)) {
            return false;
        }
    }
    return results.size() <= 1 && (results.empty() || numeric(results[0]));
}

std::string FuncType::toString() const {
    std::string s = "(";
    for (usize i = 0; i < params.size(); ++i) {
        s += (i != 0 ? ", " : "") + std::string(detail::toString(params[i]));
    }
    s += ") -> ";
    if (results.empty()) {
        s += "()";
    }
    for (usize i = 0; i < results.size(); ++i) {
        s += (i != 0 ? ", " : "") + std::string(detail::toString(results[i]));
    }
    return s;
}

std::string signatureString(const FuncType& type) {
    const auto letter = [](ValType t) {
        switch (t) {
        case ValType::I32: return 'i';
        case ValType::I64: return 'I';
        case ValType::F32: return 'f';
        case ValType::F64: return 'F';
        default: return '?';
        }
    };
    std::string s = "(";
    for (const ValType t : type.params) {
        s += letter(t);
    }
    s += ')';
    for (const ValType t : type.results) {
        s += letter(t);
    }
    return s;
}

std::string_view toString(ValType type) noexcept {
    switch (type) {
    case ValType::I32: return "i32";
    case ValType::I64: return "i64";
    case ValType::F32: return "f32";
    case ValType::F64: return "f64";
    case ValType::V128: return "v128";
    case ValType::FuncRef: return "funcref";
    case ValType::ExternRef: return "externref";
    case ValType::Other: break;
    }
    return "ref";
}

const FuncType* WasmModuleInfo::exportedFunction(std::string_view name) const noexcept {
    for (const WasmExport& e : exports) {
        if (e.kind == ExternKind::Function && e.name == name) {
            if (e.index < functionTypes.size() && functionTypes[e.index] < types.size()) {
                return &types[functionTypes[e.index]];
            }
            return nullptr;
        }
    }
    return nullptr;
}

bool WasmModuleInfo::exportsMemory() const noexcept {
    for (const WasmExport& e : exports) {
        if (e.kind == ExternKind::Memory && e.name == "memory") {
            return true;
        }
    }
    return false;
}

Result<WasmModuleInfo> parseModule(cysokl::ByteSpan bytes, std::string& error) {
    static constexpr unsigned char kHeader[8] = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00};
    if (bytes.size() < sizeof(kHeader) || std::memcmp(bytes.data(), kHeader, sizeof(kHeader)) != 0) {
        error = "not a WebAssembly 1.0 binary module (bad magic number or version)";
        return Status(ErrorCode::InvalidData, "Not a WebAssembly binary module");
    }
    WasmModuleInfo info;
    std::vector<Global> globals;
    std::optional<u32> stackName;
    Reader r(bytes);
    r.skip(sizeof(kHeader));
    while (!r.done()) {
        const u8 id = r.byte();
        const u32 size = r.u32v();
        Reader s = r.sub(size);
        if (r.failed()) {
            return malformed(r, error);
        }
        switch (id) {
        case 1: { // types
            const u32 count = s.u32v();
            for (u32 i = 0; i < count && !s.failed(); ++i) {
                const u8 form = s.byte();
                if (form != 0x60) {
                    error = "type " + std::to_string(i) + " uses the GC proposal, which is not supported";
                    return Status(ErrorCode::NotSupported, "WebAssembly GC types are not supported");
                }
                FuncType t;
                const u32 np = s.u32v();
                for (u32 p = 0; p < np && !s.failed(); ++p) {
                    t.params.push_back(valType(s));
                }
                const u32 nr = s.u32v();
                for (u32 p = 0; p < nr && !s.failed(); ++p) {
                    t.results.push_back(valType(s));
                }
                info.types.push_back(std::move(t));
            }
            break;
        }
        case 2: { // imports
            const u32 count = s.u32v();
            for (u32 i = 0; i < count && !s.failed(); ++i) {
                WasmImport imp;
                imp.module = s.name();
                imp.name = s.name();
                const u8 kind = s.byte();
                switch (kind) {
                case 0:
                    imp.kind = ExternKind::Function;
                    imp.typeIndex = s.u32v();
                    info.functionTypes.push_back(imp.typeIndex);
                    break;
                case 1:
                    imp.kind = ExternKind::Table;
                    (void)valType(s);
                    limits(s);
                    break;
                case 2:
                    imp.kind = ExternKind::Memory;
                    limits(s);
                    break;
                case 3:
                    imp.kind = ExternKind::Global;
                    globals.push_back({valType(s), s.byte() == 1, 0});
                    break;
                case 4:
                    imp.kind = ExternKind::Tag;
                    (void)s.byte();
                    (void)s.u32v();
                    break;
                default:
                    s.fail("unknown import kind");
                    break;
                }
                info.imports.push_back(std::move(imp));
            }
            break;
        }
        case 3: { // functions
            const u32 count = s.u32v();
            for (u32 i = 0; i < count && !s.failed(); ++i) {
                info.functionTypes.push_back(s.u32v());
            }
            break;
        }
        case 0: { // custom
            Reader names = s;
            if (names.name() == "name") {
                stackName = stackPointerByName(names);
            }
            break;
        }
        case 6: { // globals: read for the stack pointer only, the engine validates them
            Reader g = s;
            const u32 count = g.u32v();
            for (u32 i = 0; i < count && !g.failed(); ++i) {
                globals.push_back(definedGlobal(g));
            }
            if (g.failed()) {
                globals.clear();
            }
            break;
        }
        case 8: // start
            info.startFunction = s.u32v();
            break;
        case 7: { // exports
            const u32 count = s.u32v();
            for (u32 i = 0; i < count && !s.failed(); ++i) {
                WasmExport e;
                e.name = s.name();
                const u8 kind = s.byte();
                if (kind > 4) {
                    s.fail("unknown export kind");
                    break;
                }
                e.kind = static_cast<ExternKind>(kind);
                e.index = s.u32v();
                info.exports.push_back(std::move(e));
            }
            break;
        }
        default:
            break; // the code itself is the engine's business
        }
        if (s.failed()) {
            return malformed(s, error);
        }
    }
    if (r.failed()) {
        return malformed(r, error);
    }
    for (const u32 t : info.functionTypes) {
        if (t >= info.types.size()) {
            error = "malformed WebAssembly module: a function names an unknown type";
            return Status(ErrorCode::InvalidData, "Malformed WebAssembly module");
        }
    }
    if (info.startFunction && (*info.startFunction >= info.functionTypes.size() ||
                               info.types[info.functionTypes[*info.startFunction]] != FuncType{})) {
        error = "malformed WebAssembly module: its start function is unknown, takes a parameter or returns a value";
        return Status(ErrorCode::InvalidData, "Malformed WebAssembly module");
    }
    info.stackPointer = findStackPointer(globals, info.exports, stackName);
    return info;
}

std::string initializerName(std::string_view name) { return "cybryd:" + std::string(name); }

std::vector<u8> adaptModule(cysokl::ByteSpan bytes, WasmModuleInfo& info) {
    constexpr usize kHeaderSize = 8;
    constexpr u8 kExportSection = 7;
    constexpr u8 kStartSection = 8;
    const auto* data = reinterpret_cast<const u8*>(bytes.data());
    const auto runs = [&](const WasmExport& e, std::string_view name) {
        return e.kind == ExternKind::Function && e.name == name && e.index < info.functionTypes.size() &&
               info.types[info.functionTypes[e.index]] == FuncType{};
    };
    std::vector<u8> entries;
    u32 count = 0;
    const auto add = [&](std::string_view name, ExternKind kind, u32 index) {
        writeExport(entries, name, kind, index);
        ++count;
    };
    info.start.clear();
    if (info.startFunction) {
        info.start.push_back(initializerName("start"));
        add(info.start.back(), ExternKind::Function, *info.startFunction);
    }
    for (const std::string_view name : kInitializers) {
        for (const WasmExport& e : info.exports) {
            if (runs(e, name)) {
                info.start.push_back(initializerName(name));
            }
        }
    }
    if (info.start.empty() && !info.stackPointer) {
        return std::vector<u8>(data, data + bytes.size());
    }
    for (const WasmExport& e : info.exports) {
        const bool initializer = runs(e, kInitializers[0]) || runs(e, kInitializers[1]);
        add(initializer ? initializerName(e.name) : e.name, e.kind, e.index);
    }
    if (info.stackPointer) {
        add(kStackExport, ExternKind::Global, *info.stackPointer); // last: Wasm3 keeps one name per global
    }
    std::vector<u8> section;
    writeLeb(section, count);
    section.insert(section.end(), entries.begin(), entries.end());

    std::vector<u8> out(data, data + kHeaderSize);
    bool written = false;
    const auto write = [&] {
        if (!written) {
            out.push_back(kExportSection);
            writeLeb(out, static_cast<u32>(section.size()));
            out.insert(out.end(), section.begin(), section.end());
            written = true;
        }
    };
    Reader r(bytes); // parseModule read it: the section sizes are right
    r.skip(kHeaderSize);
    while (!r.done()) {
        const usize begin = r.pos();
        const u8 id = r.byte();
        r.skip(r.u32v());
        if (id >= kExportSection && id <= 12) { // its place: after the globals (and tags, 13), before start and the code
            write();
        }
        if (id != kExportSection && id != kStartSection) {
            out.insert(out.end(), data + begin, data + r.pos());
        }
    }
    write();
    return out;
}

} // namespace cybryd::wasm::detail
