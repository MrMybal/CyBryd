// CyBryd - wasm/Wasm3Engine.cpp
// The Wasm3 engine (third_party/wasm3, MIT): a small interpreter, one Wasm3 runtime (stack, memory) per instance.
//
// Budget and deadline: Wasm3 calls a yield hook at every call and loop iteration. CyBryd builds Wasm3 with that
// hook renamed to cybryd_wasm3_yield (CyBrydWasm.cmake), defined here: it counts down the active instance's budget
// and checks its deadline every so many steps. The budget is therefore counted in calls and loop iterations, not in
// instructions. The instructions that go through a block of memory call cybryd_wasm3_charge, for its size.
//
// Nested calls: Wasm3 moves its stack base to the caller's frame while a host function runs, so a host function can
// call back into the guest. Wasm3 does not reload its memory pointer after a host function returns normally,
// though: if a nested call grew the memory and it moved, the host function traps instead of letting the guest go
// on with a stale pointer.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "WasmEngine.h"

#include <m3_env.h>
#include <wasm3.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace cybryd::wasm::detail {
namespace {

constexpr const char* kBudgetTrap = "[cybryd] instruction budget exhausted";
constexpr const char* kDeadlineTrap = "[cybryd] execution time exceeded";
constexpr const char* kHostTrap = "[cybryd] host call failed";
constexpr const char* kMovedTrap = "[cybryd] linear memory moved during a nested call (not supported by Wasm3)";

class Wasm3Instance;
thread_local Wasm3Instance* tActive = nullptr;

class Wasm3Module final : public IWasmModule {
public:
    std::vector<u8> bytes; ///< Wasm3 refers to the binary while a module parsed from it lives.
};

struct Binding {
    Wasm3Instance* instance = nullptr;
    const HostFunction* function = nullptr;
};

char letter(ValType t) {
    switch (t) {
    case ValType::I64: return 'I';
    case ValType::F32: return 'f';
    case ValType::F64: return 'F';
    default: return 'i';
    }
}

/// "i(iI)": Wasm3's notation, result first.
std::string wasm3Signature(const FuncType& type) {
    std::string s(1, type.results.empty() ? 'v' : letter(type.results[0]));
    s += '(';
    for (const ValType t : type.params) {
        s += letter(t);
    }
    s += ')';
    return s;
}

const void* trampoline(IM3Runtime runtime, IM3ImportContext ctx, uint64_t* sp, void* mem);

class Wasm3Instance final : public IWasmInstance {
public:
    Wasm3Instance(std::shared_ptr<Wasm3Module> module, void* user) : module_(std::move(module)), user_(user) {}
    ~Wasm3Instance() override {
        if (runtime_ != nullptr) {
            m3_FreeRuntime(runtime_); // frees the loaded module too
        }
    }

    Status create(IM3Environment env, HostFunctions imports, const InstanceConfig& config, std::string& error) {
        runtime_ = m3_NewRuntime(env, config.stackBytes, this);
        if (runtime_ == nullptr) {
            error = "m3_NewRuntime failed";
            return Status(ErrorCode::OutOfMemory, "Could not create a Wasm3 runtime");
        }
        IM3Module module = nullptr;
        M3Result r = m3_ParseModule(env, &module, module_->bytes.data(), static_cast<uint32_t>(module_->bytes.size()));
        if (r != m3Err_none) {
            error = r;
            return Status(ErrorCode::InvalidData, "Wasm3 could not parse the module");
        }
        r = m3_LoadModule(runtime_, module);
        if (r != m3Err_none) {
            m3_FreeModule(module);
            error = r;
            return Status(ErrorCode::InvalidData, "Wasm3 could not load the module");
        }
        // The memory limit lowers the maximum page count: memory.grow past it returns -1. (Wasm3's own memoryLimit
        // only caps the allocation and still reports the growth, which is not the contract.)
        if (config.maxMemoryBytes != 0 && runtime_->memory.pageSize != 0) {
            M3Memory& memory = runtime_->memory;
            const u64 limitPages = config.maxMemoryBytes / memory.pageSize;
            const u64 pages = std::max<u64>(memory.numPages, std::min<u64>(memory.maxPages, limitPages));
            memory.maxPages = static_cast<u32>(pages);
        }
        bindings_.reserve(imports.size());
        signatures_.reserve(imports.size());
        for (const HostFunction& f : imports) {
            bindings_.push_back({this, &f});
            signatures_.push_back(wasm3Signature(f.type));
        }
        for (usize i = 0; i < imports.size(); ++i) {
            const std::string name(imports[i].name);
            r = m3_LinkRawFunctionEx(module, "cybryd", name.c_str(), signatures_[i].c_str(), &trampoline, &bindings_[i]);
            if (r != m3Err_none && r != m3Err_functionLookupFailed) {
                error = std::string(r) + " (cybryd." + name + ")";
                return Status(ErrorCode::InvalidData, "Wasm3 could not link a host function");
            }
        }
        stackPointer_ = m3_FindGlobal(module, kStackExport);
        r = m3_CompileModule(module);
        if (r != m3Err_none) {
            error = errorText(r);
            return Status(ErrorCode::InvalidData, "Wasm3 could not compile the module");
        }
        return Status::success();
    }

    [[nodiscard]] void* user() const noexcept override { return user_; }

    [[nodiscard]] std::span<std::byte> memory() noexcept override {
        uint32_t size = 0;
        uint8_t* base = m3_GetMemory(runtime_, &size, 0);
        return base != nullptr ? std::span<std::byte>(reinterpret_cast<std::byte*>(base), size) : std::span<std::byte>{};
    }

    [[nodiscard]] Status call(std::string_view exportName, const FuncType& type, std::span<const u64> args,
                              std::span<u64> results, std::string& trap) override {
        IM3Function fn = function(exportName);
        if (fn == nullptr) {
            trap = "unknown export " + std::string(exportName);
            return Status(ErrorCode::NotFound, "Unknown export");
        }
        std::array<u64, 16> in{};
        std::array<const void*, 16> argPtrs{};
        if (args.size() > in.size() || results.size() > 1) {
            return Status(ErrorCode::InvalidArgument, "Too many arguments or results");
        }
        for (usize i = 0; i < args.size(); ++i) {
            in[i] = args[i]; // i32 and f32 sit in the low bytes, as Wasm3 reads them
            argPtrs[i] = &in[i];
        }
        M3Result r = m3Err_none;
        {
            Active active(this);
            r = m3_Call(fn, static_cast<uint32_t>(args.size()), argPtrs.data());
        }
        if (r != m3Err_none) {
            if (r == kBudgetTrap || r == kDeadlineTrap) {
                trap = r;
                return Status(ErrorCode::Timeout, "Instruction budget or time exhausted");
            }
            trap = r == kHostTrap ? std::string("host call failed") : errorText(r);
            return Status(ErrorCode::Internal, "Wasm trap");
        }
        if (!results.empty()) {
            u64 out = 0;
            std::array<const void*, 1> outPtrs{&out};
            r = m3_GetResults(fn, 1, outPtrs.data());
            if (r != m3Err_none) {
                trap = r;
                return Status(ErrorCode::Internal, "Could not read the Wasm3 result");
            }
            results[0] = type.results[0] == ValType::I32 || type.results[0] == ValType::F32
                             ? static_cast<u64>(static_cast<u32>(out))
                             : out;
        }
        return Status::success();
    }

    [[nodiscard]] std::optional<u32> stackPointer() noexcept override {
        M3TaggedValue value{};
        if (stackPointer_ == nullptr || m3_GetGlobal(stackPointer_, &value) != m3Err_none) {
            return std::nullopt;
        }
        return value.value.i32;
    }
    void setStackPointer(u32 value) noexcept override {
        M3TaggedValue tagged{};
        tagged.type = c_m3Type_i32;
        tagged.value.i32 = value;
        (void)m3_SetGlobal(stackPointer_, &tagged);
    }

    void setLimits(u64 instructions, Clock::time_point deadline) noexcept override {
        budget_ = instructions;
        remaining_ = instructions;
        timed_ = deadline != Clock::time_point::max();
        if (timed_) {
            clock_.start(Clock::now(), deadline);
        }
    }

    /// The yield hook of the active instance.
    M3Result yield() noexcept {
        if (budget_ != 0) {
            if (remaining_ == 0) {
                return kBudgetTrap;
            }
            --remaining_;
        }
        return timed_ && clock_.step() ? kDeadlineTrap : m3Err_none;
    }

    /// The active instance filled, copied or moved a block of memory.
    M3Result charge(u64 bytes) noexcept {
        if (budget_ != 0) {
            const u64 steps = bytes / 256; // about what a loop does in one turn
            if (remaining_ <= steps) {
                remaining_ = 0;
                return kBudgetTrap;
            }
            remaining_ -= steps;
        }
        return timed_ && clock_.read() ? kDeadlineTrap : m3Err_none;
    }

    const void* hostCall(const HostFunction& f, uint64_t* sp, void* mem) noexcept {
        const usize nr = f.type.results.size();
        std::array<u64, 16> slots{};
        for (usize i = 0; i < f.type.params.size() && i < slots.size(); ++i) {
            slots[i] = sp[nr + i];
            if (f.type.params[i] == ValType::I32 || f.type.params[i] == ValType::F32) {
                slots[i] &= 0xFFFFFFFFu;
            }
        }
        const Status st = f.callback(*this, slots.data());
        uint32_t size = 0;
        const bool moved = m3_GetMemory(runtime_, &size, 0) != mem && mem != nullptr;
        if (st.failed()) {
            return kHostTrap;
        }
        if (moved) {
            return kMovedTrap;
        }
        if (nr != 0) {
            sp[0] = slots[0];
        }
        return m3Err_none;
    }

private:
    /// Makes this instance the one the yield hook counts for, for the duration of a call.
    class Active {
    public:
        explicit Active(Wasm3Instance* instance) noexcept : previous_(tActive) { tActive = instance; }
        ~Active() { tActive = previous_; }
        Active(const Active&) = delete;
        Active& operator=(const Active&) = delete;

    private:
        Wasm3Instance* previous_;
    };

    IM3Function function(std::string_view name) {
        const std::string key(name);
        if (const auto it = functions_.find(key); it != functions_.end()) {
            return it->second;
        }
        IM3Function fn = nullptr;
        if (m3_FindFunction(&fn, runtime_, key.c_str()) != m3Err_none) {
            return nullptr;
        }
        functions_.emplace(key, fn);
        return fn;
    }

    std::string errorText(M3Result r) {
        std::string text = r;
        M3ErrorInfo info{};
        m3_GetErrorInfo(runtime_, &info);
        if (info.message != nullptr && info.message[0] != 0) {
            text += ": ";
            text += info.message;
        }
        return text;
    }

    std::shared_ptr<Wasm3Module> module_;
    void* user_ = nullptr;
    IM3Runtime runtime_ = nullptr;
    IM3Global stackPointer_ = nullptr;
    std::vector<Binding> bindings_;
    std::vector<std::string> signatures_;
    std::unordered_map<std::string, IM3Function> functions_;
    u64 budget_ = 0;
    u64 remaining_ = 0;
    bool timed_ = false;
    BudgetClock clock_{1024};
};

const void* trampoline(IM3Runtime runtime, IM3ImportContext ctx, uint64_t* sp, void* mem) {
    (void)runtime;
    const auto* b = static_cast<const Binding*>(ctx->userdata);
    return b->instance->hostCall(*b->function, sp, mem);
}

class Wasm3Engine final : public IWasmEngine {
public:
    explicit Wasm3Engine(HostFunctions imports) : imports_(imports) {}
    ~Wasm3Engine() override {
        if (env_ != nullptr) {
            m3_FreeEnvironment(env_);
        }
    }

    Status init() {
        env_ = m3_NewEnvironment();
        return env_ != nullptr ? Status::success() : Status(ErrorCode::OutOfMemory, "Could not create a Wasm3 environment");
    }

    [[nodiscard]] std::string_view name() const noexcept override { return "wasm3"; }
    [[nodiscard]] EngineFeatures features() const noexcept override {
        return EngineFeatures::InstructionBudget | EngineFeatures::MemoryLimit |
               EngineFeatures::Interpreter;
    }

    [[nodiscard]] Result<std::shared_ptr<IWasmModule>> compile(cysokl::ByteSpan bytes, std::string& error) override {
        auto module = std::make_shared<Wasm3Module>();
        const auto* data = reinterpret_cast<const u8*>(bytes.data());
        module->bytes.assign(data, data + bytes.size());
        // Parsing checks the structure; the code is compiled (and validated) per instance.
        IM3Module parsed = nullptr;
        const M3Result r = m3_ParseModule(env_, &parsed, module->bytes.data(), static_cast<uint32_t>(module->bytes.size()));
        if (r != m3Err_none) {
            error = r;
            return Status(ErrorCode::InvalidData, "Wasm3 refused the module");
        }
        m3_FreeModule(parsed);
        return std::shared_ptr<IWasmModule>(std::move(module));
    }

    [[nodiscard]] Result<std::unique_ptr<IWasmInstance>> instantiate(const std::shared_ptr<IWasmModule>& module,
                                                                     const InstanceConfig& config,
                                                                     std::string& error) override {
        auto instance = std::make_unique<Wasm3Instance>(std::static_pointer_cast<Wasm3Module>(module), config.user);
        CY_TRY(instance->create(env_, imports_, config, error));
        return std::unique_ptr<IWasmInstance>(std::move(instance));
    }

private:
    HostFunctions imports_;
    IM3Environment env_ = nullptr;
};

} // namespace

Result<std::unique_ptr<IWasmEngine>> createWasm3Engine(HostFunctions imports) {
    auto engine = std::make_unique<Wasm3Engine>(imports);
    CY_TRY(engine->init());
    return std::unique_ptr<IWasmEngine>(std::move(engine));
}

} // namespace cybryd::wasm::detail

/// Wasm3's yield hook (m3_Yield, renamed for CyBryd's build of Wasm3; see CyBrydWasm.cmake).
extern "C" M3Result cybryd_wasm3_yield(void) {
    using cybryd::wasm::detail::tActive;
    return tActive != nullptr ? tActive->yield() : m3Err_none;
}

/// CyBryd's patch of Wasm3: an instruction went through that many bytes of memory.
extern "C" M3Result cybryd_wasm3_charge(uint64_t bytes) {
    using cybryd::wasm::detail::tActive;
    return tActive != nullptr ? tActive->charge(bytes) : m3Err_none;
}
