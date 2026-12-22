// CyBryd - wasm/WasmtimeEngine.cpp
// The Wasmtime engine (third_party/wasmtime, prebuilt C API, Apache-2.0 with LLVM exception): Cranelift JIT, fuel
// metering, a store limiter for linear memory.
//
// One linker per engine holds the CyBryd host functions (store-independent definitions). Every instance has its own
// store, whose data is the instance. A host callback runs with the caller's context: nested calls into the guest and
// memory access made while it runs use that context, as Wasmtime requires.
//
// Fuel cannot tell the time: the time limit is an "epoch", a number that compiled code compares at each loop turn and
// call. A thread of the engine (Alarm) changes it when the deadline of a call in progress comes; each store that sees it
// change reads the clock and stops, or goes on.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "WasmEngine.h"

#include <wasmtime.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(__SANITIZE_ADDRESS__)
#define CYBRYD_WASMTIME_UNDER_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CYBRYD_WASMTIME_UNDER_ASAN 1
#endif
#endif
#ifndef CYBRYD_WASMTIME_UNDER_ASAN
#define CYBRYD_WASMTIME_UNDER_ASAN 0
#endif

namespace cybryd::wasm::detail {
namespace {

std::string errorText(wasmtime_error_t* error) {
    wasm_name_t message;
    wasmtime_error_message(error, &message);
    std::string text(message.data, message.size);
    wasm_byte_vec_delete(&message);
    wasmtime_error_delete(error);
    return text;
}

std::string trapText(const wasm_trap_t* trap) {
    wasm_message_t message;
    wasm_trap_message(trap, &message);
    std::string text(message.data, message.size);
    wasm_byte_vec_delete(&message);
    while (!text.empty() && text.back() == '\0') {
        text.pop_back();
    }
    return text;
}

wasm_valkind_t kindOf(ValType t) {
    switch (t) {
    case ValType::I64: return WASM_I64;
    case ValType::F32: return WASM_F32;
    case ValType::F64: return WASM_F64;
    default: return WASM_I32;
    }
}

wasm_functype_t* functypeOf(const FuncType& type) {
    wasm_valtype_vec_t params;
    wasm_valtype_vec_t results;
    wasm_valtype_vec_new_uninitialized(&params, type.params.size());
    wasm_valtype_vec_new_uninitialized(&results, type.results.size());
    for (usize i = 0; i < type.params.size(); ++i) {
        params.data[i] = wasm_valtype_new(kindOf(type.params[i]));
    }
    for (usize i = 0; i < type.results.size(); ++i) {
        results.data[i] = wasm_valtype_new(kindOf(type.results[i]));
    }
    return wasm_functype_new(&params, &results);
}

u64 toSlot(const wasmtime_val_t& v) {
    switch (v.kind) {
    case WASMTIME_I64: return static_cast<u64>(v.of.i64);
    case WASMTIME_F32: {
        u32 bits = 0;
        std::memcpy(&bits, &v.of.f32, sizeof(bits));
        return bits;
    }
    case WASMTIME_F64: {
        u64 bits = 0;
        std::memcpy(&bits, &v.of.f64, sizeof(bits));
        return bits;
    }
    default: return static_cast<u32>(v.of.i32);
    }
}

wasmtime_val_t fromSlot(ValType type, u64 slot) {
    wasmtime_val_t v;
    std::memset(&v, 0, sizeof(v));
    switch (type) {
    case ValType::I64:
        v.kind = WASMTIME_I64;
        v.of.i64 = static_cast<int64_t>(slot);
        break;
    case ValType::F32: {
        v.kind = WASMTIME_F32;
        const u32 bits = static_cast<u32>(slot);
        std::memcpy(&v.of.f32, &bits, sizeof(bits));
        break;
    }
    case ValType::F64:
        v.kind = WASMTIME_F64;
        std::memcpy(&v.of.f64, &slot, sizeof(slot));
        break;
    default:
        v.kind = WASMTIME_I32;
        v.of.i32 = static_cast<int32_t>(static_cast<u32>(slot));
        break;
    }
    return v;
}

class WasmtimeModule final : public IWasmModule {
public:
    ~WasmtimeModule() override {
        if (module != nullptr) {
            wasmtime_module_delete(module);
        }
    }
    wasmtime_module_t* module = nullptr;
};

/// Moves the epoch of the engine on when the deadline of a call in progress comes. Its thread starts with the first
/// call that has a deadline, and sleeps until the next one.
class Alarm {
public:
    using Clock = std::chrono::steady_clock;

    ~Alarm() {
        if (thread_.joinable()) {
            {
                std::scoped_lock lock(mutex_);
                over_ = true;
            }
            wake_.notify_one();
            thread_.join();
        }
    }

    void setEngine(wasm_engine_t* engine) noexcept { engine_ = engine; }

    void add(Clock::time_point deadline) {
        bool sooner = false;
        {
            std::scoped_lock lock(mutex_);
            deadlines_.push_back(deadline);
            sooner = deadline < next_;
            if (!thread_.joinable()) {
                thread_ = std::thread([this] { run(); });
            }
        }
        if (sooner) {
            wake_.notify_one();
        }
    }
    /// The thread is not woken for it: it finds out at the deadline.
    void remove(Clock::time_point deadline) noexcept {
        std::scoped_lock lock(mutex_);
        if (const auto it = std::find(deadlines_.begin(), deadlines_.end(), deadline); it != deadlines_.end()) {
            deadlines_.erase(it);
        }
    }

private:
    void run() noexcept {
        std::unique_lock lock(mutex_);
        while (!over_) {
            const Clock::time_point now = Clock::now();
            if (std::erase_if(deadlines_, [now](Clock::time_point t) { return t <= now; }) != 0) {
                wasmtime_engine_increment_epoch(engine_);
            }
            const auto first = std::min_element(deadlines_.begin(), deadlines_.end());
            next_ = first != deadlines_.end() ? *first : Clock::time_point::max();
            if (first != deadlines_.end()) {
                wake_.wait_until(lock, next_);
            } else {
                wake_.wait(lock);
            }
        }
    }

    wasm_engine_t* engine_ = nullptr;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<Clock::time_point> deadlines_; ///< of the calls in progress
    Clock::time_point next_ = Clock::time_point::max(); ///< what the thread sleeps until
    bool over_ = false;
    std::thread thread_;
};

class WasmtimeInstance final : public IWasmInstance {
public:
    WasmtimeInstance(std::shared_ptr<WasmtimeModule> module, void* user, Alarm& alarm)
        : module_(std::move(module)), user_(user), alarm_(&alarm) {}
    ~WasmtimeInstance() override {
        if (store_ != nullptr) {
            wasmtime_store_delete(store_);
        }
    }

    Status create(wasm_engine_t* engine, const wasmtime_linker_t* linker, const InstanceConfig& config,
                  std::string& error) {
        store_ = wasmtime_store_new(engine, this, nullptr);
        if (store_ == nullptr) {
            error = "wasmtime_store_new failed";
            return Status(ErrorCode::OutOfMemory, "Could not create a Wasmtime store");
        }
        context_ = wasmtime_store_context(store_);
        wasmtime_store_epoch_deadline_callback(store_, &epochChanged, this, nullptr);
        const int64_t memoryLimit = config.maxMemoryBytes == 0
                                        ? -1
                                        : static_cast<int64_t>(std::min<u64>(config.maxMemoryBytes,
                                                                             std::numeric_limits<int64_t>::max()));
        wasmtime_store_limiter(store_, memoryLimit, -1, -1, -1, -1);
        // Copying the data segments takes fuel. None of the module's code runs here.
        if (wasmtime_error_t* e = wasmtime_context_set_fuel(context_, std::numeric_limits<u64>::max())) {
            error = errorText(e);
            return Status(ErrorCode::Internal, "Could not set the Wasmtime fuel");
        }
        wasm_trap_t* trap = nullptr;
        if (wasmtime_error_t* e = wasmtime_linker_instantiate(linker, context_, module_->module, &instance_, &trap)) {
            error = errorText(e);
            return Status(ErrorCode::InvalidData, "Wasmtime could not instantiate the module");
        }
        if (trap != nullptr) {
            error = trapText(trap);
            wasm_trap_delete(trap);
            return Status(ErrorCode::InvalidData, "Wasmtime could not instantiate the module");
        }
        wasmtime_extern_t item;
        if (wasmtime_instance_export_get(context_, &instance_, "memory", 6, &item)) {
            if (item.kind == WASMTIME_EXTERN_MEMORY) {
                memory_ = item.of.memory;
                hasMemory_ = true;
            }
            wasmtime_extern_delete(&item);
        }
        if (wasmtime_instance_export_get(context_, &instance_, kStackExport, std::strlen(kStackExport), &item)) {
            if (item.kind == WASMTIME_EXTERN_GLOBAL) {
                stackPointer_ = item.of.global;
                hasStackPointer_ = true;
            }
            wasmtime_extern_delete(&item);
        }
        return Status::success();
    }

    [[nodiscard]] void* user() const noexcept override { return user_; }

    [[nodiscard]] std::span<std::byte> memory() noexcept override {
        if (!hasMemory_) {
            return {};
        }
        auto* base = reinterpret_cast<std::byte*>(wasmtime_memory_data(context_, &memory_));
        const usize size = wasmtime_memory_data_size(context_, &memory_);
        return base != nullptr ? std::span<std::byte>(base, size) : std::span<std::byte>{};
    }

    [[nodiscard]] Status call(std::string_view exportName, const FuncType& type, std::span<const u64> args,
                              std::span<u64> results, std::string& trap) override {
        const wasmtime_func_t* fn = function(exportName);
        if (fn == nullptr) {
            trap = "unknown export " + std::string(exportName);
            return Status(ErrorCode::NotFound, "Unknown export");
        }
        std::array<wasmtime_val_t, 16> in{};
        std::array<wasmtime_val_t, 1> out{};
        if (args.size() > in.size() || results.size() > out.size()) {
            return Status(ErrorCode::InvalidArgument, "Too many arguments or results");
        }
        for (usize i = 0; i < args.size(); ++i) {
            in[i] = fromSlot(type.params[i], args[i]);
        }
        if (depth_ == 0) {
            if (wasmtime_error_t* e = wasmtime_context_set_fuel(
                    context_, budget_ == 0 ? std::numeric_limits<u64>::max() : budget_)) {
                trap = errorText(e);
                return Status(ErrorCode::Internal, "Could not set the Wasmtime fuel");
            }
            timeUp_ = false;
            wasmtime_context_set_epoch_deadline(context_, 1);
        }
        const bool alarmed = depth_ == 0 && deadline_ != Clock::time_point::max();
        const Clock::time_point deadline = deadline_;
        if (alarmed) {
            try {
                alarm_->add(deadline);
            } catch (const std::exception&) {
                return Status(ErrorCode::Internal, "Could not start the thread of the time limit");
            }
        }
        ++depth_;
        wasm_trap_t* t = nullptr;
        wasmtime_error_t* e = wasmtime_func_call(context_, fn, in.data(), args.size(), out.data(), results.size(), &t);
        --depth_;
        if (alarmed) {
            alarm_->remove(deadline);
        }
        if (e != nullptr) {
            trap = errorText(e);
            if (timeUp_) {
                return Status(ErrorCode::Timeout, "Time exhausted");
            }
            return Status(ErrorCode::Internal, "Wasm trap");
        }
        if (t != nullptr) {
            trap = trapText(t);
            wasmtime_trap_code_t code = 0;
            const bool coded = wasmtime_trap_code(t, &code);
            wasm_trap_delete(t);
            if (coded && code == WASMTIME_TRAP_CODE_OUT_OF_FUEL) {
                return Status(ErrorCode::Timeout, "Instruction budget exhausted");
            }
            return Status(ErrorCode::Internal, "Wasm trap");
        }
        for (usize i = 0; i < results.size(); ++i) {
            results[i] = toSlot(out[i]);
        }
        return Status::success();
    }

    [[nodiscard]] std::optional<u32> stackPointer() noexcept override {
        if (!hasStackPointer_) {
            return std::nullopt;
        }
        wasmtime_val_t value;
        wasmtime_global_get(context_, &stackPointer_, &value);
        return static_cast<u32>(value.of.i32);
    }
    void setStackPointer(u32 value) noexcept override {
        if (hasStackPointer_) {
            const wasmtime_val_t v = fromSlot(ValType::I32, value);
            if (wasmtime_error_t* e = wasmtime_global_set(context_, &stackPointer_, &v)) {
                wasmtime_error_delete(e);
            }
        }
    }

    void setLimits(u64 instructions, Clock::time_point deadline) noexcept override {
        budget_ = instructions;
        deadline_ = deadline;
    }

    /// Runs a host function of this instance with the caller's context.
    wasm_trap_t* hostCall(const HostFunction& f, wasmtime_caller_t* caller, const wasmtime_val_t* args, usize nargs,
                          wasmtime_val_t* results, usize nresults) noexcept {
        std::array<u64, 8> slots{};
        if (nargs > slots.size()) {
            static constexpr std::string_view kTooMany = "too many host function arguments";
            return wasmtime_trap_new(kTooMany.data(), kTooMany.size());
        }
        for (usize i = 0; i < nargs; ++i) {
            slots[i] = toSlot(args[i]);
        }
        wasmtime_context_t* saved = context_;
        context_ = wasmtime_caller_context(caller);
        const Status st = f.callback(*this, slots.data());
        context_ = saved;
        if (st.failed()) {
            const char* message = st.message() != nullptr ? st.message() : "host call failed";
            return wasmtime_trap_new(message, std::strlen(message));
        }
        for (usize i = 0; i < nresults; ++i) {
            results[i] = fromSlot(f.type.results[i], slots[i]);
        }
        return nullptr;
    }

private:
    /// The epoch moved on, maybe for another instance.
    static wasmtime_error_t* epochChanged(const wasmtime_context_t*, void* data, uint64_t* delta,
                                          wasmtime_update_deadline_kind_t* kind) {
        auto* self = static_cast<WasmtimeInstance*>(data);
        if (Clock::now() >= self->deadline_) {
            self->timeUp_ = true;
            return wasmtime_error_new("execution time exceeded");
        }
        *delta = 1;
        *kind = WASMTIME_UPDATE_DEADLINE_CONTINUE;
        return nullptr;
    }

    const wasmtime_func_t* function(std::string_view name) {
        const std::string key(name);
        if (const auto it = functions_.find(key); it != functions_.end()) {
            return &it->second;
        }
        wasmtime_extern_t item;
        if (!wasmtime_instance_export_get(context_, &instance_, key.data(), key.size(), &item)) {
            return nullptr;
        }
        if (item.kind != WASMTIME_EXTERN_FUNC) {
            wasmtime_extern_delete(&item);
            return nullptr;
        }
        const auto [it, inserted] = functions_.emplace(key, item.of.func);
        return &it->second;
    }

    std::shared_ptr<WasmtimeModule> module_;
    void* user_ = nullptr;
    wasmtime_store_t* store_ = nullptr;
    wasmtime_context_t* context_ = nullptr;
    wasmtime_instance_t instance_{};
    wasmtime_memory_t memory_{};
    bool hasMemory_ = false;
    wasmtime_global_t stackPointer_{};
    bool hasStackPointer_ = false;
    std::unordered_map<std::string, wasmtime_func_t> functions_;
    Alarm* alarm_;
    u64 budget_ = 0;
    Clock::time_point deadline_ = Clock::time_point::max();
    bool timeUp_ = false;
    u32 depth_ = 0;
};

wasm_trap_t* hostCallback(void* env, wasmtime_caller_t* caller, const wasmtime_val_t* args, size_t nargs,
                          wasmtime_val_t* results, size_t nresults) {
    const auto* f = static_cast<const HostFunction*>(env);
    auto* self = static_cast<WasmtimeInstance*>(wasmtime_context_get_data(wasmtime_caller_context(caller)));
    if (self == nullptr || f == nullptr) {
        static constexpr std::string_view kNoInstance = "no CyBryd instance for this call";
        return wasmtime_trap_new(kNoInstance.data(), kNoInstance.size());
    }
    return self->hostCall(*f, caller, args, nargs, results, nresults);
}

class WasmtimeEngine final : public IWasmEngine {
public:
    ~WasmtimeEngine() override {
        alarm_.reset(); // before the engine it uses
        if (linker_ != nullptr) {
            wasmtime_linker_delete(linker_);
        }
        if (engine_ != nullptr) {
            wasm_engine_delete(engine_);
        }
    }

    Status init(HostFunctions imports, std::string& error) {
        wasm_config_t* config = wasm_config_new();
        if (config == nullptr) {
            return Status(ErrorCode::OutOfMemory, "Could not create a Wasmtime configuration");
        }
        wasmtime_config_consume_fuel_set(config, true);
        wasmtime_config_epoch_interruption_set(config, true);
#if CYBRYD_WASMTIME_UNDER_ASAN
        // AddressSanitizer's exception handler runs before Wasmtime's and ends the process on the access violations
        // Wasmtime uses as traps (guard pages): explicit bounds checks instead.
        wasmtime_config_signals_based_traps_set(config, false);
#endif
        engine_ = wasm_engine_new_with_config(config); // Takes the configuration.
        if (engine_ == nullptr) {
            error = "wasm_engine_new_with_config failed";
            return Status(ErrorCode::Internal, "Could not create the Wasmtime engine");
        }
        alarm_.emplace();
        alarm_->setEngine(engine_);
        linker_ = wasmtime_linker_new(engine_);
        for (const HostFunction& f : imports) {
            wasm_functype_t* type = functypeOf(f.type);
            wasmtime_error_t* e = wasmtime_linker_define_func(
                linker_, kImportModule.data(), kImportModule.size(), f.name.data(), f.name.size(), type, &hostCallback,
                const_cast<HostFunction*>(&f), nullptr);
            wasm_functype_delete(type);
            if (e != nullptr) {
                error = errorText(e);
                return Status(ErrorCode::Internal, "Could not define a CyBryd host function in Wasmtime");
            }
        }
        return Status::success();
    }

    [[nodiscard]] std::string_view name() const noexcept override { return "wasmtime"; }
    [[nodiscard]] EngineFeatures features() const noexcept override {
        return EngineFeatures::InstructionBudget | EngineFeatures::MemoryLimit | EngineFeatures::Jit;
    }

    [[nodiscard]] Result<std::shared_ptr<IWasmModule>> compile(cysokl::ByteSpan bytes, std::string& error) override {
        auto module = std::make_shared<WasmtimeModule>();
        if (wasmtime_error_t* e = wasmtime_module_new(engine_, reinterpret_cast<const uint8_t*>(bytes.data()),
                                                      bytes.size(), &module->module)) {
            error = errorText(e);
            return Status(ErrorCode::InvalidData, "Wasmtime refused the module");
        }
        return std::shared_ptr<IWasmModule>(std::move(module));
    }

    [[nodiscard]] Result<std::unique_ptr<IWasmInstance>> instantiate(const std::shared_ptr<IWasmModule>& module,
                                                                     const InstanceConfig& config,
                                                                     std::string& error) override {
        auto instance =
            std::make_unique<WasmtimeInstance>(std::static_pointer_cast<WasmtimeModule>(module), config.user, *alarm_);
        CY_TRY(instance->create(engine_, linker_, config, error));
        return std::unique_ptr<IWasmInstance>(std::move(instance));
    }

private:
    wasm_engine_t* engine_ = nullptr;
    wasmtime_linker_t* linker_ = nullptr;
    std::optional<Alarm> alarm_;
};

} // namespace

Result<std::unique_ptr<IWasmEngine>> createWasmtimeEngine(HostFunctions imports) {
    auto engine = std::make_unique<WasmtimeEngine>();
    std::string error;
    CY_TRY(engine->init(imports, error));
    return std::unique_ptr<IWasmEngine>(std::move(engine));
}

} // namespace cybryd::wasm::detail
