// CyBryd - ConnectionList.cpp
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#include "cybryd/sdk/ConnectionList.h"

#include <algorithm>
#include <utility>

namespace cybryd {

Result<cysigyr::SignalConnectionId> ConnectionList::connect(const Binder& binder, const ExposedType& type,
                                                            std::string_view signal, ObjectHandle self,
                                                            cysigyr::ScriptCallable callback, ModuleId owner) {
    // Everything that may run out of memory comes first: a connection made is a connection remembered.
    Connection made{self, std::string(signal), cysigyr::kInvalidSignalConnection};
    if (connections_.size() == connections_.capacity()) {
        connections_.reserve(std::max<usize>(8, connections_.size() * 2));
    }
    CY_TRY_ASSIGN(made.id, binder.connect(type, signal, self, std::move(callback), owner));
    if (Status st = binder.host().objects().retain(self); st.failed()) {
        (void)binder.disconnect(type, signal, self, made.id);
        return st;
    }
    const cysigyr::SignalConnectionId id = made.id;
    connections_.push_back(std::move(made));
    return id;
}

Status ConnectionList::disconnect(const Binder& binder, const ExposedType& type, std::string_view signal,
                                  ObjectHandle self, cysigyr::SignalConnectionId id) {
    const auto it = std::find_if(connections_.begin(), connections_.end(), [&](const Connection& c) {
        return c.id == id && c.object == self && c.signal == signal;
    });
    if (it == connections_.end()) {
        return Status(ErrorCode::PermissionDenied, "This script has no such connection on this signal");
    }
    const Status st = binder.disconnect(type, signal, self, id);
    if (st.failed() && st.code() != ErrorCode::NotFound) {
        return st; // still connected: undone with the script
    }
    connections_.erase(it);
    (void)binder.host().objects().release(self);
    return st;
}

void ConnectionList::clear(const Binder& binder) noexcept {
    const std::vector<Connection> all = std::exchange(connections_, {});
    for (const Connection& c : all) {
        if (auto type = binder.typeOf(c.object); type.ok()) {
            (void)binder.disconnect(*type.value(), c.signal, c.object, c.id);
        }
        (void)binder.host().objects().release(c.object); // InvalidState when the object died meanwhile
    }
}

} // namespace cybryd
