// CyBryd - sdk/ConnectionList.h
// The signal connections a script made: the ones it may undo, and the ones that go with it. Connection ids are
// numbers in a row shared by every signal of the process, so a script can guess those of the engine or of another
// script: a runtime never passes an id a script gave it to Binder::disconnect, it goes through this list.
//
// Each connection keeps one reference on its object's handle, so that it can be undone when the script goes away
// even if nothing else refers to the object any more. Not thread-safe: used under the script lock.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"
#include "cybryd/sdk/Binder.h"

#include <string>
#include <string_view>
#include <vector>

namespace cybryd {

class ConnectionList {
public:
    /// Binder::connect, and remembers the connection.
    [[nodiscard]] CYBRYD_SDK_API Result<cysigyr::SignalConnectionId> connect(const Binder& binder, const ExposedType& type,
                                                                            std::string_view signal, ObjectHandle self,
                                                                            cysigyr::ScriptCallable callback,
                                                                            ModuleId owner);
    /// Undoes a connection of this list. PermissionDenied for any other id, whether it exists or not.
    [[nodiscard]] CYBRYD_SDK_API Status disconnect(const Binder& binder, const ExposedType& type, std::string_view signal,
                                                   ObjectHandle self, cysigyr::SignalConnectionId id);
    /// Undoes them all (the script goes away).
    CYBRYD_SDK_API void clear(const Binder& binder) noexcept;

private:
    struct Connection {
        ObjectHandle object;
        std::string signal;
        cysigyr::SignalConnectionId id = cysigyr::kInvalidSignalConnection;
    };
    std::vector<Connection> connections_;
};

} // namespace cybryd
