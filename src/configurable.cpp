#include "configurable.h"

#include <utility>

std::vector<Configurable::Factory>& Configurable::Registry() {
    // Function-local so it exists before any static registration runs.
    static std::vector<Factory> registry;
    return registry;
}

bool Configurable::Register(Factory factory) {
    Registry().push_back(std::move(factory));
    return true;
}
