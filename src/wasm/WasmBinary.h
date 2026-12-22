// CyBryd - wasm/WasmBinary.h (private)
// Reads what the runtime needs from a WebAssembly binary before any engine sees it: function types, imports and
// exports. The same checks then apply to every engine (an import outside the CyBryd ABI, an export the host
// cannot call), with the same diagnostics. Validation of the code itself is the engine's job.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cybryd::wasm::detail {

enum class ValType : u8 {
    I32,
    I64,
    F32,
    F64,
    V128,
    FuncRef,
    ExternRef,
    Other, ///< A reference type of the GC proposal.
};

struct FuncType {
    std::vector<ValType> params;
    std::vector<ValType> results;

    /// Only i32 / i64 / f32 / f64 parameters and at most one such result: what the host can call.
    [[nodiscard]] bool isCallable() const noexcept;
    /// "(i32, i64) -> f64", for messages.
    [[nodiscard]] std::string toString() const;
    friend bool operator==(const FuncType&, const FuncType&) = default;
};

enum class ExternKind : u8 {
    Function = 0,
    Table = 1,
    Memory = 2,
    Global = 3,
    Tag = 4,
};

struct WasmImport {
    std::string module;
    std::string name;
    ExternKind kind = ExternKind::Function;
    u32 typeIndex = 0; ///< Functions only.
};

struct WasmExport {
    std::string name;
    ExternKind kind = ExternKind::Function;
    u32 index = 0;
};

/// The name the global of the stack pointer is exported under (exportStackPointer).
inline constexpr const char* kStackExport = "cybryd:stack";

struct WasmModuleInfo {
    std::vector<FuncType> types;
    std::vector<WasmImport> imports;
    std::vector<u32> functionTypes; ///< Type index of every function, imported ones first.
    std::vector<WasmExport> exports;
    /// The global a compiler keeps the stack pointer of the module in (LLVM's __stack_pointer: C, C++, Rust, Zig, ...),
    /// known by its name or, in a stripped module, as the only mutable i32 that does not start at zero. A module
    /// without one (written by hand) has no stack in its linear memory.
    std::optional<u32> stackPointer;

    /// The type of an exported function, or nullptr.
    [[nodiscard]] const FuncType* exportedFunction(std::string_view name) const noexcept;
    [[nodiscard]] bool exportsMemory() const noexcept;
};

/// Parses the sections the runtime needs. InvalidData on a malformed binary, with the details (and the byte offset)
/// in `error`.
[[nodiscard]] Result<WasmModuleInfo> parseModule(cysokl::ByteSpan bytes, std::string& error);

/// The same module, exporting its stack pointer as kStackExport when it has one: a trap leaves it where it was in
/// the function that trapped, and only the host can put it back.
[[nodiscard]] std::vector<u8> exportStackPointer(cysokl::ByteSpan bytes, const WasmModuleInfo& info);

[[nodiscard]] std::string_view toString(ValType type) noexcept;

} // namespace cybryd::wasm::detail
