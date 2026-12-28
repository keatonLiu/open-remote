#pragma once

#include "protocol.h"

namespace uuremote {

class InputInjector {
public:
    static void Inject(const InputEventPayload& ev);
};

} // namespace uuremote
