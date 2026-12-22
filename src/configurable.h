#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

class Configuration;

// Base class for anything selected by an identifier in the configuration file.
// Create() instantiates each registered factory to query HandlesDriverID(), so
// derived constructors must be cheap and side-effect-free; acquire OS resources
// in Configure() or Open() instead.
class Configurable {
public:
    using Factory = std::function<std::unique_ptr<Configurable>()>;

    virtual ~Configurable() = default;

    virtual bool HandlesDriverID(const std::string& id) const = 0;
    virtual void Configure(const Configuration& config) = 0;

    // Called by each driver that is compiled into the binary.
    static bool Register(Factory factory);

    // Returns a new instance of the first registered T that handles id, or null.
    template <class T>
    static std::unique_ptr<T> Create(const std::string& id) {
        for (const Factory& factory : Registry()) {
            std::unique_ptr<Configurable> candidate = factory();
            const T* typed = dynamic_cast<const T*>(candidate.get());
            if (typed && typed->HandlesDriverID(id)) {
                // Ownership moves to a pointer of the requested type.
                return std::unique_ptr<T>(dynamic_cast<T*>(candidate.release()));
            }
        }
        return nullptr;
    }

private:
    static std::vector<Factory>& Registry();
};
