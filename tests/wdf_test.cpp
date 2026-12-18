// Copyright (c) Microsoft Corporation
// SPDX-License-Identifier: MIT

#define CATCH_CONFIG_MAIN
#if !defined(CMAKE_NUGET)
#include <catch2/catch_all.hpp>
#else
#include <catch2/catch.hpp>
#endif
#include "usersim/wdf.h"

// The following must be included _after_ wdf.h.
#include "cxplat_passed_test_log.h"
CATCH_REGISTER_LISTENER(cxplat_passed_test_log)

#define IOCTL_KMDF_HELLO_WORLD_CTL_METHOD_BUFFERED 1

TEST_CASE("DriverEntry", "[wdf]")
{
    HMODULE module = LoadLibraryW(L"sample.dll");
    REQUIRE(module != nullptr);

    WDFDRIVER driver = usersim_get_driver_from_module(module);
    REQUIRE(driver != nullptr);

    WDFDEVICE device_handle = usersim_get_device_by_name(driver, L"No such device");
    REQUIRE(device_handle == nullptr);

    device_handle = usersim_get_device_by_name(driver, nullptr);
    REQUIRE(device_handle != nullptr);

    // Send an unrecognized ioctl.
    DWORD bytes_returned;
    BOOL ok = usersim_device_io_control(device_handle, 0, nullptr, 0, nullptr, 0, &bytes_returned, nullptr);
    REQUIRE(!ok);

    // Send an ioctl with invalid parameters.
    ok = usersim_device_io_control(
        device_handle, IOCTL_KMDF_HELLO_WORLD_CTL_METHOD_BUFFERED, nullptr, 0, nullptr, 0, &bytes_returned, nullptr);
    REQUIRE(!ok);

    // Send an ioctl with valid parameters.
    uint64_t input = 42;
    uint64_t output;
    ok = usersim_device_io_control(
        device_handle,
        IOCTL_KMDF_HELLO_WORLD_CTL_METHOD_BUFFERED,
        &input,
        sizeof(input),
        &output,
        sizeof(output),
        &bytes_returned,
        nullptr);
    REQUIRE(ok);
    REQUIRE(bytes_returned == sizeof(output));
    REQUIRE(output == input);

    if (module) {
        FreeLibrary(module);
    }
}

extern "C"
{
    __declspec(dllimport) const WDFFUNC* UsersimWdfFunctions;
    __declspec(dllimport) PWDF_DRIVER_GLOBALS UsersimWdfDriverGlobals;
}

TEST_CASE("WdfDriverCreate", "[wdf]")
{
    DRIVER_OBJECT driver_object = {0};
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, nullptr);

    WdfDriverCreate_t* WdfDriverCreate = (WdfDriverCreate_t*)UsersimWdfFunctions[WdfDriverCreateTableIndex];
    WDFDRIVER driver = nullptr;
    DECLARE_CONST_UNICODE_STRING(registry_path, L"");
    NTSTATUS status =
        WdfDriverCreate(UsersimWdfDriverGlobals, &driver_object, &registry_path, nullptr, &config, &driver);
    REQUIRE(status == STATUS_SUCCESS);
    REQUIRE(driver != nullptr);

    // Verify that a duplicate create fails.
    status = WdfDriverCreate(UsersimWdfDriverGlobals, &driver_object, &registry_path, nullptr, &config, &driver);
    REQUIRE(status == STATUS_DRIVER_INTERNAL_ERROR);

    UsersimWdfDriverGlobals->Driver = nullptr;
}

NTSTATUS
driver_query_volume_information(_In_ WDFDEVICE device, _Inout_ IRP* irp)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(irp);
    return STATUS_SUCCESS;
}

struct _wdf_control_device_init_free_functor
{
    void
    operator()(void* memory)
    {
        WdfDeviceInitFree_t* WdfDeviceInitFree = (WdfDeviceInitFree_t*)UsersimWdfFunctions[WdfDeviceInitFreeTableIndex];
        WdfDeviceInitFree(UsersimWdfDriverGlobals, (PWDFDEVICE_INIT)memory);
    }
};

struct _wdf_control_device_free_functor
{
    void
    operator()(void* memory)
    {
        // Free device, which will free the control device object.
        WdfObjectDelete_t* WdfObjectDelete = (WdfObjectDelete_t*)UsersimWdfFunctions[WdfObjectDeleteTableIndex];
        WdfObjectDelete(UsersimWdfDriverGlobals, (WDFDEVICE)memory);
    }
};

static WDFDEVICE
_test_create_device(
    WDFDRIVER driver,
    _In_ PCWSTR device_name,
    _In_ PCWSTR symbolic_device_name,
    _In_opt_ const WDF_FILEOBJECT_CONFIG* file_config = nullptr,
    _In_opt_ const WDF_OBJECT_ATTRIBUTES* file_attributes = nullptr)
{
    // Allocate control device object.  For usage discussion, see
    // https://learn.microsoft.com/en-us/windows-hardware/drivers/wdf/using-control-device-objects#creating-a-control-device-object
    WdfControlDeviceInitAllocate_t* WdfControlDeviceInitAllocate =
        (WdfControlDeviceInitAllocate_t*)UsersimWdfFunctions[WdfControlDeviceInitAllocateTableIndex];
    DECLARE_CONST_UNICODE_STRING(security_descriptor, L"");
    std::unique_ptr<WDFDEVICE_INIT, _wdf_control_device_init_free_functor> init(
        WdfControlDeviceInitAllocate(UsersimWdfDriverGlobals, driver, &security_descriptor));
    REQUIRE(init != nullptr);

    // Set device type.
    WdfDeviceInitSetDeviceType_t* WdfDeviceInitSetDeviceType =
        (WdfDeviceInitSetDeviceType_t*)UsersimWdfFunctions[WdfDeviceInitSetDeviceTypeTableIndex];
    WdfDeviceInitSetDeviceType(UsersimWdfDriverGlobals, init.get(), FILE_DEVICE_NULL);

    // Set device characteristics.
    WdfDeviceInitSetCharacteristics_t* WdfDeviceInitSetCharacteristics =
        (WdfDeviceInitSetCharacteristics_t*)UsersimWdfFunctions[WdfDeviceInitSetCharacteristicsTableIndex];
    WdfDeviceInitSetCharacteristics(UsersimWdfDriverGlobals, init.get(), FILE_DEVICE_SECURE_OPEN, FALSE);

    // Set device name.
    UNICODE_STRING unicode_device_name;
    RtlInitUnicodeString(&unicode_device_name, device_name);
    WdfDeviceInitAssignName_t* WdfDeviceInitAssignName =
        (WdfDeviceInitAssignName_t*)UsersimWdfFunctions[WdfDeviceInitAssignNameTableIndex];
    NTSTATUS status = WdfDeviceInitAssignName(UsersimWdfDriverGlobals, init.get(), &unicode_device_name);
    REQUIRE(status == STATUS_SUCCESS);

    // Set file object config.
    WDF_OBJECT_ATTRIBUTES attributes = file_attributes ? *file_attributes : WDF_OBJECT_ATTRIBUTES{};
    WDF_FILEOBJECT_CONFIG file_object_config = file_config ? *file_config : WDF_FILEOBJECT_CONFIG{};
    WdfDeviceInitSetFileObjectConfig_t* WdfDeviceInitSetFileObjectConfig =
        (WdfDeviceInitSetFileObjectConfig_t*)UsersimWdfFunctions[WdfDeviceInitSetFileObjectConfigTableIndex];
    WdfDeviceInitSetFileObjectConfig(UsersimWdfDriverGlobals, init.get(), &file_object_config, &attributes);

    WdfDeviceInitAssignWdmIrpPreprocessCallback_t* WdfDeviceInitAssignWdmIrpPreprocessCallback =
        (WdfDeviceInitAssignWdmIrpPreprocessCallback_t*)
            UsersimWdfFunctions[WdfDeviceInitAssignWdmIrpPreprocessCallbackTableIndex];
    status = WdfDeviceInitAssignWdmIrpPreprocessCallback(
        UsersimWdfDriverGlobals, init.get(), driver_query_volume_information, IRP_MJ_QUERY_VOLUME_INFORMATION, NULL, 0);
    REQUIRE(status == STATUS_SUCCESS);

    // Create device.
    WDFDEVICE temporary_device = nullptr;
    WdfDeviceCreate_t* WdfDeviceCreate = (WdfDeviceCreate_t*)UsersimWdfFunctions[WdfDeviceCreateTableIndex];
    WDFDEVICE_INIT* temporary_init = init.release();
    std::unique_ptr<void*, _wdf_control_device_free_functor> device;
    status = WdfDeviceCreate(UsersimWdfDriverGlobals, &temporary_init, nullptr, &temporary_device);
    device.reset((void**)temporary_device);
    init.reset(temporary_init);
    REQUIRE(status == STATUS_SUCCESS);
    REQUIRE(device != nullptr);

    WdfDeviceWdmGetDeviceObject_t* WdfDeviceWdmGetDeviceObject =
        (WdfDeviceWdmGetDeviceObject_t*)UsersimWdfFunctions[WdfDeviceWdmGetDeviceObjectTableIndex];
    PDEVICE_OBJECT device_object = WdfDeviceWdmGetDeviceObject(UsersimWdfDriverGlobals, device.get());
    REQUIRE(device_object != nullptr);

    // Create symbolic link for control object for user mode.
    UNICODE_STRING unicode_symbolic_device_name;
    RtlInitUnicodeString(&unicode_symbolic_device_name, symbolic_device_name);
    WdfDeviceCreateSymbolicLink_t* WdfDeviceCreateSymbolicLink =
        (WdfDeviceCreateSymbolicLink_t*)UsersimWdfFunctions[WdfDeviceCreateSymbolicLinkTableIndex];
    status = WdfDeviceCreateSymbolicLink(UsersimWdfDriverGlobals, device.get(), &unicode_symbolic_device_name);
    REQUIRE(status == STATUS_SUCCESS);

    // Create an I/O queue.
    WDF_IO_QUEUE_CONFIG io_queue_configuration = {0};
    WdfIoQueueCreate_t* WdfIoQueueCreate = (WdfIoQueueCreate_t*)UsersimWdfFunctions[WdfIoQueueCreateTableIndex];
#pragma warning(suppress : 28193) // status must be inspected
    status = WdfIoQueueCreate(
        UsersimWdfDriverGlobals, device.get(), &io_queue_configuration, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    REQUIRE(status == STATUS_SUCCESS);

    // Finish initializing the control device object.
    WdfControlFinishInitializing_t* WdfControlFinishInitializing =
        (WdfControlFinishInitializing_t*)UsersimWdfFunctions[WdfControlFinishInitializingTableIndex];
    WdfControlFinishInitializing(UsersimWdfDriverGlobals, device.get());

    // Verify we can look up the device by name.
    WDFDEVICE device2 = usersim_get_device_by_name(driver, device_name);
    REQUIRE(device2 == device.get());

    return device.release();
}

TEST_CASE("WdfDeviceCreate", "[wdf]")
{
    // Create driver to hold device.
    DRIVER_OBJECT driver_object = {0};
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, nullptr);
    WdfDriverCreate_t* WdfDriverCreate = (WdfDriverCreate_t*)UsersimWdfFunctions[WdfDriverCreateTableIndex];
    WDFDRIVER driver = nullptr;
    DECLARE_CONST_UNICODE_STRING(registry_path, L"");
    NTSTATUS status =
        WdfDriverCreate(UsersimWdfDriverGlobals, &driver_object, &registry_path, nullptr, &config, &driver);
    REQUIRE(status == STATUS_SUCCESS);

    std::unique_ptr<void*, _wdf_control_device_free_functor> device1;
    device1.reset((void**)_test_create_device(driver, L"test device name 1", L"symbolic device name 1"));
    std::unique_ptr<void*, _wdf_control_device_free_functor> device2;
    device2.reset((void**)_test_create_device(driver, L"test device name 2", L"symbolic device name 2"));
    std::unique_ptr<void*, _wdf_control_device_free_functor> device3;
    device3.reset((void**)_test_create_device(driver, L"test device name 3", L"symbolic device name 3"));

    // Free device3, which will free the control device object.
    // This tests a driver explicitly freeing a device.
    WdfObjectDelete_t* WdfObjectDelete = (WdfObjectDelete_t*)UsersimWdfFunctions[WdfObjectDeleteTableIndex];
    WdfObjectDelete(UsersimWdfDriverGlobals, (WDFDEVICE)device3.release());

    // Verify that device3 is no longer found.
    REQUIRE(usersim_get_device_by_name(driver, L"test device name 3") == nullptr);

    // Free the other devices remaining in the driver as if the driver were now
    // getting cleaned up.
    while (!driver_object.devices.empty()) {
        PDEVICE_OBJECT device_object = driver_object.devices.back();
        // Free device, which will free the control device object.
        WdfObjectDelete_t* WdfObjectDelete = (WdfObjectDelete_t*)UsersimWdfFunctions[WdfObjectDeleteTableIndex];
        WdfObjectDelete(UsersimWdfDriverGlobals, (WDFOBJECT)device_object);
    }
    device1.release();
    device2.release();

    // Verify that no devices are found for this driver.
    REQUIRE(usersim_get_device_by_name(driver, nullptr) == nullptr);

    UsersimWdfDriverGlobals->Driver = nullptr;
}

namespace {
struct file_context
{
    uint64_t value;
};

const WDF_OBJECT_CONTEXT_TYPE_INFO file_context_type = {
    sizeof(WDF_OBJECT_CONTEXT_TYPE_INFO), "file_context", sizeof(file_context), nullptr, nullptr};

struct file_events
{
    uint32_t created = 0;
    uint32_t cleanup = 0;
    uint32_t closed = 0;
    uint32_t object_cleanup = 0;
    uint32_t destroyed = 0;
    bool reject_create = false;
    bool close_in_request = false;
};
file_events events;

file_context*
get_context(WDFFILEOBJECT file)
{
    auto* get = (WdfObjectGetTypedContextWorker_t*)UsersimWdfFunctions[WdfObjectGetTypedContextWorkerTableIndex];
    return static_cast<file_context*>(get(UsersimWdfDriverGlobals, file, &file_context_type));
}

void
file_create(WDFDEVICE device, WDFREQUEST request, WDFFILEOBJECT file)
{
    UNREFERENCED_PARAMETER(device);
    auto* get_file = (WdfRequestGetFileObject_t*)UsersimWdfFunctions[WdfRequestGetFileObjectTableIndex];
    auto* complete = (WdfRequestComplete_t*)UsersimWdfFunctions[WdfRequestCompleteTableIndex];
    REQUIRE(get_file(UsersimWdfDriverGlobals, request) == file);
    REQUIRE(get_context(file) != nullptr);
    REQUIRE(get_context(file)->value == 0);
    events.created++;
    complete(UsersimWdfDriverGlobals, request, events.reject_create ? STATUS_ACCESS_DENIED : STATUS_SUCCESS);
}

void
file_control(WDFQUEUE queue, WDFREQUEST request, size_t output_size, size_t input_size, unsigned long code)
{
    UNREFERENCED_PARAMETER(queue);
    UNREFERENCED_PARAMETER(output_size);
    UNREFERENCED_PARAMETER(input_size);
    auto* get_file = (WdfRequestGetFileObject_t*)UsersimWdfFunctions[WdfRequestGetFileObjectTableIndex];
    auto* get_input = (WdfRequestRetrieveInputBuffer_t*)UsersimWdfFunctions[WdfRequestRetrieveInputBufferTableIndex];
    auto* get_output = (WdfRequestRetrieveOutputBuffer_t*)UsersimWdfFunctions[WdfRequestRetrieveOutputBufferTableIndex];
    auto* complete =
        (WdfRequestCompleteWithInformation_t*)UsersimWdfFunctions[WdfRequestCompleteWithInformationTableIndex];
    WDFFILEOBJECT file = get_file(UsersimWdfDriverGlobals, request);
    REQUIRE(file != nullptr);
    auto* context = get_context(file);
    REQUIRE(context != nullptr);
    PVOID buffer = nullptr;
    NTSTATUS status;
    ULONG_PTR returned = 0;
    if (code == 1) {
        status = get_input(UsersimWdfDriverGlobals, request, sizeof(context->value), &buffer, nullptr);
        if (NT_SUCCESS(status)) {
            memcpy(&context->value, buffer, sizeof(context->value));
        }
    } else {
        status = get_output(UsersimWdfDriverGlobals, request, sizeof(context->value), &buffer, nullptr);
        if (NT_SUCCESS(status)) {
            memcpy(buffer, &context->value, sizeof(context->value));
            returned = sizeof(context->value);
        }
    }
    if (events.close_in_request) {
        REQUIRE(usersim_close_file(file));
        REQUIRE(events.cleanup == 1);
        REQUIRE(events.closed == 0);
        REQUIRE(get_context(file) == context);
    }
    complete(UsersimWdfDriverGlobals, request, status, returned);
}

class file_fixture
{
  public:
    file_fixture(size_t size_override = 0)
    {
        try {
            initialize(size_override);
        } catch (...) {
            cleanup();
            throw;
        }
    }

    ~file_fixture() { cleanup(); }

    void
    delete_device()
    {
        auto* remove = (WdfObjectDelete_t*)UsersimWdfFunctions[WdfObjectDeleteTableIndex];
        remove(UsersimWdfDriverGlobals, device);
        device = nullptr;
    }

    DRIVER_OBJECT driver_object{};
    WDFDEVICE device = nullptr;

  private:
    void
    initialize(size_t size_override)
    {
        events = {};
        WDF_DRIVER_CONFIG config;
        WDF_DRIVER_CONFIG_INIT(&config, nullptr);
        auto* create = (WdfDriverCreate_t*)UsersimWdfFunctions[WdfDriverCreateTableIndex];
        DECLARE_CONST_UNICODE_STRING(path, L"");
        WDFDRIVER driver = nullptr;
        REQUIRE(create(UsersimWdfDriverGlobals, &driver_object, &path, nullptr, &config, &driver) == STATUS_SUCCESS);
        WDF_FILEOBJECT_CONFIG files{};
        files.Size = sizeof(files);
        files.FileObjectClass = WdfFileObjectWdfCannotUseFsContexts;
        files.EvtDeviceFileCreate = file_create;
        files.EvtFileCleanup = +[](WDFFILEOBJECT) { events.cleanup++; };
        files.EvtFileClose = +[](WDFFILEOBJECT file) {
            CHECK(get_context(file) != nullptr);
            events.closed++;
        };
        WDF_OBJECT_ATTRIBUTES attributes{};
        attributes.Size = sizeof(attributes);
        attributes.ContextTypeInfo = &file_context_type;
        attributes.ContextSizeOverride = size_override;
        attributes.EvtCleanupCallback = +[](WDFOBJECT file) {
            CHECK(get_context(file) != nullptr);
            events.object_cleanup++;
        };
        attributes.EvtDestroyCallback = +[](WDFOBJECT file) {
            CHECK(get_context(file) != nullptr);
            events.destroyed++;
        };
        device = _test_create_device(driver, L"file context device", L"file context symbolic", &files, &attributes);
        WDF_IO_QUEUE_CONFIG queue{};
        queue.EvtIoDeviceControl = file_control;
        auto* create_queue = (WdfIoQueueCreate_t*)UsersimWdfFunctions[WdfIoQueueCreateTableIndex];
        REQUIRE(create_queue(UsersimWdfDriverGlobals, device, &queue, nullptr, nullptr) == STATUS_SUCCESS);
    }

    void
    cleanup()
    {
        if (device) {
            delete_device();
        }
        UsersimWdfDriverGlobals->Driver = nullptr;
    }
};

using file_handle = std::unique_ptr<void, decltype(&usersim_close_file)>;
} // namespace

TEST_CASE("WDF file contexts persist independently across requests", "[wdf]")
{
    file_fixture fixture(sizeof(file_context) + 16);
    file_handle first(usersim_create_file(fixture.device), usersim_close_file);
    file_handle second(usersim_create_file(fixture.device), usersim_close_file);
    REQUIRE(first.get() != INVALID_HANDLE_VALUE);
    REQUIRE(second.get() != INVALID_HANDLE_VALUE);
    REQUIRE(events.created == 2);
    uint64_t input = 42, output = 0;
    DWORD returned = 0;
    REQUIRE(usersim_device_io_control(first.get(), 1, &input, sizeof(input), nullptr, 0, &returned, nullptr));
    REQUIRE(returned == 0);
    REQUIRE(usersim_device_io_control(first.get(), 2, nullptr, 0, &output, sizeof(output), &returned, nullptr));
    REQUIRE(returned == sizeof(output));
    REQUIRE(output == input);
    REQUIRE(usersim_device_io_control(second.get(), 2, nullptr, 0, &output, sizeof(output), &returned, nullptr));
    REQUIRE(output == 0);
    const WDF_OBJECT_CONTEXT_TYPE_INFO other = file_context_type;
    auto* get = (WdfObjectGetTypedContextWorker_t*)UsersimWdfFunctions[WdfObjectGetTypedContextWorkerTableIndex];
    REQUIRE(get(UsersimWdfDriverGlobals, first.get(), &other) == nullptr);
    REQUIRE_FALSE(usersim_device_io_control(first.get(), 2, &input, sizeof(input), &output, 1, &returned, nullptr));
    REQUIRE(GetLastError() == ERROR_INSUFFICIENT_BUFFER);
    REQUIRE(returned == 0);
    REQUIRE_FALSE(usersim_device_io_control(first.get(), 1, &input, 1, &output, sizeof(output), &returned, nullptr));
    REQUIRE(GetLastError() == ERROR_INSUFFICIENT_BUFFER);
    REQUIRE(usersim_close_file(first.release()));
    first.reset(usersim_create_file(fixture.device));
    REQUIRE(first.get() != INVALID_HANDLE_VALUE);
    REQUIRE(usersim_device_io_control(first.get(), 2, nullptr, 0, &output, sizeof(output), &returned, nullptr));
    REQUIRE(output == 0);
}

TEST_CASE("WDF failed file creation releases context without file close", "[wdf]")
{
    file_fixture fixture;
    events.reject_create = true;
    REQUIRE(usersim_create_file(fixture.device) == INVALID_HANDLE_VALUE);
    REQUIRE(GetLastError() == ERROR_ACCESS_DENIED);
    REQUIRE(events.created == 1);
    REQUIRE(events.cleanup == 0);
    REQUIRE(events.closed == 0);
    REQUIRE(events.object_cleanup == 1);
    REQUIRE(events.destroyed == 1);
    events.reject_create = false;
    file_handle recovered(usersim_create_file(fixture.device), usersim_close_file);
    REQUIRE(recovered.get() != INVALID_HANDLE_VALUE);
}

TEST_CASE("WDF file close waits for its active request", "[wdf]")
{
    file_fixture fixture;
    HANDLE file = usersim_create_file(fixture.device);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    events.close_in_request = true;
    uint64_t output = 1;
    DWORD returned = 0;
    REQUIRE(usersim_device_io_control(file, 2, nullptr, 0, &output, sizeof(output), &returned, nullptr));
    REQUIRE(output == 0);
    REQUIRE(events.closed == 1);
    REQUIRE(events.object_cleanup == 1);
    REQUIRE(events.destroyed == 1);
    REQUIRE_FALSE(usersim_close_file(file));
    REQUIRE(GetLastError() == ERROR_INVALID_HANDLE);
}

TEST_CASE("WDF rejects a file context smaller than its registered type", "[wdf]")
{
    file_fixture fixture(1);
    REQUIRE(usersim_create_file(fixture.device) == INVALID_HANDLE_VALUE);
    REQUIRE(GetLastError() == ERROR_INVALID_PARAMETER);
    REQUIRE(events.created == 0);
    REQUIRE(events.cleanup == 0);
    REQUIRE(events.closed == 0);
    REQUIRE(events.object_cleanup == 0);
    REQUIRE(events.destroyed == 0);
}

TEST_CASE("WDF device deletion cleans up its open files", "[wdf]")
{
    file_fixture fixture;
    HANDLE file = usersim_create_file(fixture.device);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    fixture.delete_device();
    REQUIRE(events.cleanup == 1);
    REQUIRE(events.closed == 1);
    REQUIRE(events.object_cleanup == 1);
    REQUIRE(events.destroyed == 1);
    REQUIRE_FALSE(usersim_close_file(file));
    REQUIRE(GetLastError() == ERROR_INVALID_HANDLE);
}
