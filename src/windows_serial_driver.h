#pragma once

#include "serial_driver.h"

// <windows.h> is deliberately not included here: it defines a GetMessage macro
// that would rename SerialDriver::GetMessage.
class WindowsSerialDriver : public SerialDriver {
public:
    ~WindowsSerialDriver() override;

    bool HandlesDriverID(const std::string& id) const override;
    void Open() override;

protected:
    void InterruptServiceRoutine() override;
    WriteTiming WriteRaw(const std::string& bytes) override;

private:
    void Close();

    void* port_ = nullptr;  // HANDLEs
    void* read_event_ = nullptr;
    void* write_event_ = nullptr;
    void* comm_event_ = nullptr;
};
