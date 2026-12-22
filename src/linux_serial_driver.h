#pragma once

#include "serial_driver.h"

class LinuxSerialDriver : public SerialDriver {
public:
    ~LinuxSerialDriver() override;

    bool HandlesDriverID(const std::string& id) const override;
    void Open() override;

    struct EventCharOutcome {
        enum class Result { Set, NotFtdi, NoPermission, Failed };
        Result result = Result::Failed;
        std::string path;  // the sysfs file written, once known
        int error = 0;     // errno when result is Failed
    };

    // Turns the FTDI event character (ETX) on or off through the ftdi_sio
    // sysfs file. NotFtdi means the port has no such file. 'sysfs' is where
    // sysfs is mounted; tests pass a folder of their own.
    static EventCharOutcome SetFtdiEventChar(const std::string& port, bool enable,
                                             const std::string& sysfs = "/sys");

protected:
    void InterruptServiceRoutine() override;
    WriteTiming WriteRaw(const std::string& bytes) override;

private:
    void ApplyEventChar();

    int fd_ = -1;
};
