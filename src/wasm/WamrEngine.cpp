// CyBryd - wasm/WamrEngine.cpp
// The WAMR engine (third_party/wamr, Apache-2.0 with LLVM exception): fast interpreter, software bounds checks,
// instruction metering. WAMR keeps process-wide state (its allocator and the registered native functions): it is
// initialized with the first engine and destroyed with the last one.
//
// Host functions are WAMR "raw" natives: their arguments arrive as 64-bit cells, which is the runtime's own
// convention. The instance's state is found through the module instance's custom data. Calls made by a host
// function back into the guest reuse the instance's execution environment (WAMR supports such nested calls).
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "WasmEngine.h"

#include <wasm_export.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace cybryd::wasm::detail {
namespace {

constexpr std::string_view kBudgetMessage = "instruction limit exceeded";

class WamrInstance;

struct Global {
    std::mutex mutex;
    int users = 0;
    std::vector<std::string> names;
    std::vector<std::string> signatures;
    std::vector<NativeSymbol> symbols;
};

Global& global() {
    static Global g;
    return g;
}

/// WAMR keeps the module name pointer of registered natives: it needs static storage.
const char* moduleName() {
    static const std::string name(kImportModule);
    return name.c_str();
}

void rawNative(wasm_exec_env_t env, uint64_t* args);

Status acquireRuntime(HostFunctions imports, std::string& error) {
    Global& g = global();
    std::scoped_lock lock(g.mutex);
    if (g.users++ > 0) {
        return Status::success();
    }
    RuntimeInitArgs init;
    std::memset(&init, 0, sizeof(init));
    init.mem_alloc_type = Alloc_With_System_Allocator;
    if (!wasm_runtime_full_init(&init)) {
        g.users = 0;
        error = "wasm_runtime_full_init failed";
        return Status(ErrorCode::Internal, "Could not initialize WAMR");
    }
    // CyBryd reports what matters itself (imports are checked before WAMR sees a module); WAMR's own warnings
    // (such as a memory limit above the maximum of a module that never grows) would only go to stdout.
    wasm_runtime_set_log_level(WASM_LOG_LEVEL_ERROR);
    g.names.clear();
    g.signatures.clear();
    g.symbols.clear();
    g.names.reserve(imports.size());
    g.signatures.reserve(imports.size());
    for (const HostFunction& f : imports) {
        g.names.emplace_back(f.name);
        g.signatures.push_back(signatureString(f.type));
    }
    for (usize i = 0; i < imports.size(); ++i) {
        g.symbols.push_back({g.names[i].c_str(), reinterpret_cast<void*>(&rawNative), g.signatures[i].c_str(),
                             const_cast<HostFunction*>(&imports[i])});
    }
    if (!wasm_runtime_register_natives_raw(moduleName(), g.symbols.data(),
                                           static_cast<uint32_t>(g.symbols.size()))) {
        wasm_runtime_destroy();
        g.users = 0;
        error = "wasm_runtime_register_natives_raw failed";
        return Status(ErrorCode::Internal, "Could not register the CyBryd host functions in WAMR");
    }
    return Status::success();
}

void releaseRuntime() noexcept {
    Global& g = global();
    std::scoped_lock lock(g.mutex);
    if (--g.users > 0) {
        return;
    }
    (void)wasm_runtime_unregister_natives(moduleName(), g.symbols.data());
    wasm_runtime_destroy();
    // The three tables are given back with the last engine: clear() kept their storage until the process ended.
    std::vector<NativeSymbol>().swap(g.symbols);
    std::vector<std::string>().swap(g.names);
    std::vector<std::string>().swap(g.signatures);
}

class WamrModule final : public IWasmModule {
public:
    ~WamrModule() override {
        if (module != nullptr) {
            wasm_runtime_unload(module);
        }
    }
    std::vector<uint8_t> bytes; ///< WAMR refers to the binary while the module lives.
    wasm_module_t module = nullptr;
};

wasm_valkind_t kindOf(ValType t) {
    switch (t) {
    case ValType::I64: return WASM_I64;
    case ValType::F32: return WASM_F32;
    case ValType::F64: return WASM_F64;
    default: return WASM_I32;
    }
}

class WamrInstance final : public IWasmInstance {
public:
    WamrInstance(std::shared_ptr<WamrModule> module, void* user) : module_(std::move(module)), user_(user) {}
    ~WamrInstance() override {
        if (env_ != nullptr) {
            wasm_runtime_destroy_exec_env(env_);
        }
        if (instance_ != nullptr) {
            wasm_runtime_deinstantiate(instance_);
        }
    }

    Status create(const InstanceConfig& config, std::string& error) {
        InstantiationArgs args{};
        args.default_stack_size = config.stackBytes;
        args.host_managed_heap_size = 0;
        const u64 pages = config.maxMemoryBytes / 65536u;
        args.max_memory_pages = config.maxMemoryBytes == 0 ? 0u
                                                           : static_cast<uint32_t>(std::clamp<u64>(pages, 1u, 65536u));
        std::array<char, 256> err{};
        instance_ = wasm_runtime_instantiate_ex(module_->module, &args, err.data(), static_cast<uint32_t>(err.size()));
        if (instance_ == nullptr) {
            error = err.data();
            return Status(ErrorCode::InvalidData, "WAMR could not instantiate the module");
        }
        wasm_runtime_set_custom_data(instance_, this);
        env_ = wasm_runtime_create_exec_env(instance_, config.stackBytes);
        if (env_ == nullptr) {
            error = "could not create a WAMR execution environment";
            return Status(ErrorCode::OutOfMemory, "Could not create a WAMR execution environment");
        }
        wasm_runtime_set_instruction_refill(env_, &refill, this);
        if (wasm_global_inst_t global{}; wasm_runtime_get_export_global_inst(instance_, kStackExport, &global)) {
            stackPointer_ = global.global_data;
        }
        return Status::success();
    }

    [[nodiscard]] void* user() const noexcept override { return user_; }

    [[nodiscard]] std::span<std::byte> memory() noexcept override {
        wasm_memory_inst_t mem = wasm_runtime_get_default_memory(instance_);
        if (mem == nullptr) {
            return {};
        }
        auto* base = static_cast<std::byte*>(wasm_memory_get_base_address(mem));
        const u64 size = wasm_memory_get_cur_page_count(mem) * u64{wasm_memory_get_bytes_per_page(mem)};
        return base != nullptr ? std::span<std::byte>(base, static_cast<usize>(size)) : std::span<std::byte>{};
    }

    [[nodiscard]] Status call(std::string_view exportName, const FuncType& type, std::span<const u64> args,
                              std::span<u64> results, std::string& trap) override {
        wasm_function_inst_t fn = function(exportName);
        if (fn == nullptr) {
            trap = "unknown export " + std::string(exportName);
            return Status(ErrorCode::NotFound, "Unknown export");
        }
        std::array<wasm_val_t, 16> in{};
        std::array<wasm_val_t, 1> out{};
        if (args.size() > in.size() || results.size() > out.size()) {
            return Status(ErrorCode::InvalidArgument, "Too many arguments or results");
        }
        for (usize i = 0; i < args.size(); ++i) {
            in[i].kind = kindOf(type.params[i]);
            switch (type.params[i]) {
            case ValType::I64: in[i].of.i64 = static_cast<int64_t>(args[i]); break;
            case ValType::F32: {
                const u32 bits = static_cast<u32>(args[i]);
                std::memcpy(&in[i].of.f32, &bits, sizeof(bits));
                break;
            }
            case ValType::F64: std::memcpy(&in[i].of.f64, &args[i], sizeof(f64)); break;
            default: in[i].of.i32 = static_cast<int32_t>(static_cast<u32>(args[i])); break;
            }
        }
        if (depth_ == 0) {
            left_ = budget_;
            wasm_runtime_set_instruction_count_limit(env_, slice());
        }
        ++depth_;
        const bool ok = wasm_runtime_call_wasm_a(env_, fn, static_cast<uint32_t>(results.size()), out.data(),
                                                 static_cast<uint32_t>(args.size()), in.data());
        --depth_;
        if (!ok) {
            const char* exception = wasm_runtime_get_exception(instance_);
            trap = exception != nullptr ? exception : "trap";
            // Cleared even in a nested call: the host function that made it decides whether the failure goes on.
            wasm_runtime_clear_exception(instance_);
            if (trap.find(kBudgetMessage) != std::string::npos) {
                return Status(ErrorCode::Timeout, "Instruction budget exhausted");
            }
            return Status(ErrorCode::Internal, "Wasm trap");
        }
        for (usize i = 0; i < results.size(); ++i) {
            switch (type.results[i]) {
            case ValType::I64: results[i] = static_cast<u64>(out[i].of.i64); break;
            case ValType::F32: {
                u32 bits = 0;
                std::memcpy(&bits, &out[i].of.f32, sizeof(bits));
                results[i] = bits;
                break;
            }
            case ValType::F64: std::memcpy(&results[i], &out[i].of.f64, sizeof(f64)); break;
            default: results[i] = static_cast<u32>(out[i].of.i32); break;
            }
        }
        return Status::success();
    }

    [[nodiscard]] std::optional<u32> stackPointer() noexcept override {
        if (stackPointer_ == nullptr) {
            return std::nullopt;
        }
        u32 value = 0;
        std::memcpy(&value, stackPointer_, sizeof(value));
        return value;
    }
    void setStackPointer(u32 value) noexcept override {
        if (stackPointer_ != nullptr) {
            std::memcpy(stackPointer_, &value, sizeof(value));
        }
    }

    void setLimits(u64 instructions, Clock::time_point deadline) noexcept override {
        budget_ = instructions;
        timed_ = deadline != Clock::time_point::max();
        if (timed_) {
            clock_.start(Clock::now(), deadline);
        }
    }

    /// Called by rawNative: runs a host function of this instance.
    void hostCall(wasm_exec_env_t env, const HostFunction& f, uint64_t* args) noexcept {
        const Status st = f.callback(*this, args);
        if (st.failed()) {
            wasm_runtime_set_exception(wasm_runtime_get_module_inst(env),
                                       st.message() != nullptr ? st.message() : "host call failed");
        }
    }

private:
    /// The instructions the guest gets now, after which WAMR calls refill: a part of the budget, small enough to read
    /// the clock in time. 0 once the budget is spent, -1 without limits.
    int slice() noexcept {
        u64 count = timed_ ? clock_.every() : u64{INT_MAX};
        if (budget_ != 0) {
            count = std::min(count, left_);
            left_ -= count;
        } else if (!timed_) {
            return -1;
        }
        return static_cast<int>(count);
    }
    static int refill(wasm_exec_env_t, void* data) {
        auto* self = static_cast<WamrInstance*>(data);
        return self->timed_ && self->clock_.read() ? 0 : self->slice();
    }

    wasm_function_inst_t function(std::string_view name) {
        const std::string key(name);
        if (const auto it = functions_.find(key); it != functions_.end()) {
            return it->second;
        }
        wasm_function_inst_t fn = wasm_runtime_lookup_function(instance_, key.c_str());
        if (fn != nullptr) {
            functions_.emplace(key, fn);
        }
        return fn;
    }

    std::shared_ptr<WamrModule> module_;
    void* user_ = nullptr;
    wasm_module_inst_t instance_ = nullptr;
    wasm_exec_env_t env_ = nullptr;
    void* stackPointer_ = nullptr; ///< the storage of the global, fixed for the life of the instance
    std::unordered_map<std::string, wasm_function_inst_t> functions_;
    u64 budget_ = 0; ///< of a call
    u64 left_ = 0;   ///< of it, not yet given to WAMR
    bool timed_ = false;
    BudgetClock clock_{1u << 16u}; ///< its steps are instructions
    u32 depth_ = 0;
};

void rawNative(wasm_exec_env_t env, uint64_t* args) {
    const auto* f = static_cast<const HostFunction*>(wasm_runtime_get_function_attachment(env));
    wasm_module_inst_t inst = wasm_runtime_get_module_inst(env);
    auto* self = static_cast<WamrInstance*>(wasm_runtime_get_custom_data(inst));
    if (self == nullptr || f == nullptr) {
        wasm_runtime_set_exception(inst, "a CyBryd host function was called outside an instance");
        return;
    }
    self->hostCall(env, *f, args);
}

class WamrEngine final : public IWasmEngine {
public:
    ~WamrEngine() override {
        if (acquired_) {
            releaseRuntime();
        }
    }

    Status init(HostFunctions imports, std::string& error) {
        CY_TRY(acquireRuntime(imports, error));
        acquired_ = true;
        return Status::success();
    }

    [[nodiscard]] std::string_view name() const noexcept override { return "wamr"; }
    [[nodiscard]] EngineFeatures features() const noexcept override {
        return EngineFeatures::InstructionBudget | EngineFeatures::MemoryLimit | EngineFeatures::Interpreter;
    }

    [[nodiscard]] Result<std::shared_ptr<IWasmModule>> compile(cysokl::ByteSpan bytes, std::string& error) override {
        auto module = std::make_shared<WamrModule>();
        const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
        module->bytes.assign(data, data + bytes.size());
        std::array<char, 256> err{};
        module->module = wasm_runtime_load(module->bytes.data(), static_cast<uint32_t>(module->bytes.size()),
                                           err.data(), static_cast<uint32_t>(err.size()));
        if (module->module == nullptr) {
            error = err.data();
            return Status(ErrorCode::InvalidData, "WAMR refused the module");
        }
        return std::shared_ptr<IWasmModule>(std::move(module));
    }

    [[nodiscard]] Result<std::unique_ptr<IWasmInstance>> instantiate(const std::shared_ptr<IWasmModule>& module,
                                                                     const InstanceConfig& config,
                                                                     std::string& error) override {
        auto instance = std::make_unique<WamrInstance>(std::static_pointer_cast<WamrModule>(module), config.user);
        CY_TRY(instance->create(config, error));
        return std::unique_ptr<IWasmInstance>(std::move(instance));
    }

private:
    bool acquired_ = false;
};

} // namespace

Result<std::unique_ptr<IWasmEngine>> createWamrEngine(HostFunctions imports) {
    auto engine = std::make_unique<WamrEngine>();
    std::string error;
    CY_TRY(engine->init(imports, error));
    return std::unique_ptr<IWasmEngine>(std::move(engine));
}

} // namespace cybryd::wasm::detail
