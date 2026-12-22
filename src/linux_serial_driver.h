#pragma once

#include "serial_driver.h"

class LinuxSerialDriver : public SerialDriver {
public:
    ~LinuxSerialDriver() override;

    bool HandlesDriverID(const std::string& id) const override;
    void Open() override;

protected:
    void InterruptServiceRoutine() override;
    WriteTiming WriteRaw(const std::string& bytes) override;

private:
    int fd_ = -1;
};
