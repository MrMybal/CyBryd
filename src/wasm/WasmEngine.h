// CyBryd - wasm/WasmEngine.h (private)
// The interface every Wasm engine implements for the runtime (WAMR, Wasm3, Wasmtime). The runtime owns the policy
// (ABI, values, objects, limits); an engine only compiles, instantiates, calls and gives access to linear memory.
//
// Host functions use one calling convention for every engine: `slots` holds the parameters as 64-bit cells (i32
// zero-extended, f32 / f64 as their bits) and receives the result in slots[0]. A host function that fails traps
// the guest: the engine aborts the guest call and returns a failure, whatever the guest was doing.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "WasmBinary.h"

#include "cybryd/core/Config.h"

#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace cybryd::wasm::detail {

class IWasmInstance;

using HostCallback = Status (*)(IWasmInstance& instance, u64* slots) noexcept;

/// A function of the import module "cybryd". The list given to an engine has static storage duration.
struct HostFunction {
    std::string_view name;
    FuncType type;
    HostCallback callback = nullptr;
};

inline constexpr std::string_view kImportModule = "cybryd";

struct InstanceConfig {
    void* user = nullptr;     ///< Given back by IWasmInstance::user().
    u64 maxMemoryBytes = 0;   ///< Linear memory ceiling (0 = the module's own maximum).
    u32 stackBytes = 256 * 1024;
};

enum class EngineFeatures : u32 {
    None = 0,
    InstructionBudget = 1u << 0, ///< setLimits' instruction budget is enforced.
    MemoryLimit = 1u << 1,       ///< InstanceConfig::maxMemoryBytes is enforced.
    Deadline = 1u << 2,          ///< setLimits' deadline is checked inside guest code, not only at host calls.
    Interpreter = 1u << 3,
    Jit = 1u << 4,
};
CY_ENABLE_BITFLAGS(EngineFeatures);

class IWasmModule {
public:
    virtual ~IWasmModule() = default;
};

class IWasmInstance {
public:
    using Clock = std::chrono::steady_clock;

    virtual ~IWasmInstance() = default;

    [[nodiscard]] virtual void* user() const noexcept = 0;
    /// The exported memory as it is now (empty when the module has none). Any call into the guest may move it.
    [[nodiscard]] virtual std::span<std::byte> memory() noexcept = 0;
    /// Calls an exported function. Re-entrant: allowed while one of this instance's host functions runs.
    /// Timeout when the budget or the deadline ran out, Internal for any other trap; `trap` gets the engine's message.
    [[nodiscard]] virtual Status call(std::string_view exportName, const FuncType& type, std::span<const u64> args,
                                      std::span<u64> results, std::string& trap) = 0;
    /// The module's stack pointer: its global exported as kStackExport, nullopt when it has none.
    [[nodiscard]] virtual std::optional<u32> stackPointer() noexcept = 0;
    virtual void setStackPointer(u32 value) noexcept = 0;
    /// Limits of the calls from now on, shared by nested calls: instructions (0 = unlimited) and a deadline
    /// (time_point::max() = none; checked inside guest code only with EngineFeatures::Deadline).
    virtual void setLimits(u64 instructions, Clock::time_point deadline) noexcept = 0;
};

class IWasmEngine {
public:
    virtual ~IWasmEngine() = default;

    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual EngineFeatures features() const noexcept = 0;
    /// Validates and compiles a module. InvalidData when it is not valid; `error` gets the engine's message.
    [[nodiscard]] virtual Result<std::shared_ptr<IWasmModule>> compile(cysokl::ByteSpan bytes, std::string& error) = 0;
    /// Instantiates, linking the engine's host functions (the runtime checked the imports beforehand), and runs the
    /// start function (without limits; whether it may call the host depends on the engine). `error` gets the
    /// engine's message on failure.
    [[nodiscard]] virtual Result<std::unique_ptr<IWasmInstance>> instantiate(const std::shared_ptr<IWasmModule>& module,
                                                                             const InstanceConfig& config,
                                                                             std::string& error) = 0;
};

/// Engines of the build. `imports` (static storage) are the host functions every module may import.
using HostFunctions = std::span<const HostFunction>;
#if defined(CYBRYD_WASM_WAMR) && CYBRYD_WASM_WAMR
[[nodiscard]] Result<std::unique_ptr<IWasmEngine>> createWamrEngine(HostFunctions imports);
#endif
#if defined(CYBRYD_WASM_WASM3) && CYBRYD_WASM_WASM3
[[nodiscard]] Result<std::unique_ptr<IWasmEngine>> createWasm3Engine(HostFunctions imports);
#endif
#if defined(CYBRYD_WASM_WASMTIME) && CYBRYD_WASM_WASMTIME
[[nodiscard]] Result<std::unique_ptr<IWasmEngine>> createWasmtimeEngine(HostFunctions imports);
#endif

/// "(iIf)i": the signature string of a function type, WAMR's notation (i32 i, i64 I, f32 f, f64 F).
[[nodiscard]] std::string signatureString(const FuncType& type);

} // namespace cybryd::wasm::detail
