#include "modem.h"

DRIVER_INITIALIZE DriverEntry;

typedef struct {
    ULONG Active;
} MODEM_DEVICE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(MODEM_DEVICE_CONTEXT, ModemContext);

static VOID ModemIoControl(WDFQUEUE queue, WDFREQUEST request, size_t out_len, size_t in_len, ULONG code) {
    UNREFERENCED_PARAMETER(queue);
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    size_t info = 0;

    switch (code) {
    case QCOM_MODEM_SNAPSHOT_IOCTL: {
        QCOM_MODEM_SNAPSHOT *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            QcomModemFillSnapshot(out_buf);
            info = sizeof(*out_buf);
        }
        break;
    }
    case QCOM_MODEM_BOOT_MPSS_IOCTL: {
        QCOM_MODEM_BOOT_REPLY *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            NTSTATUS tst = QcomModemTransportStart();
            if (!NT_SUCCESS(tst)) {
                RtlZeroMemory(out_buf, sizeof(*out_buf));
                out_buf->Size = sizeof(*out_buf);
                out_buf->Step = 0u;
                out_buf->NtStatus = (dm_i32)tst;
            } else {
                (VOID)QcomMpssBootFromWindows(out_buf);
            }
            info = sizeof(*out_buf);
            status = STATUS_SUCCESS;  
        }
        break;
    }
    case QCOM_MODEM_SHUTDOWN_MPSS_IOCTL: {
        QCOM_MODEM_BOOT_REPLY *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            (VOID)QcomMpssShutdownFromWindows(out_buf);
            info = sizeof(*out_buf);
            status = STATUS_SUCCESS;
        }
        break;
    }
    case QCOM_MODEM_QRTR_TX_IOCTL: {
        UCHAR *in_buf = NULL;
        if (in_len == 0 || in_len > QCOM_MODEM_MAX_QRTR_PKT) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = WdfRequestRetrieveInputBuffer(request, in_len, (PVOID *)&in_buf, NULL);
        if (NT_SUCCESS(status)) {
            status = QcomModemQrtrSend(in_buf, (ULONG)in_len);
            if (NT_SUCCESS(status)) info = in_len;
        }
        break;
    }
    case QCOM_MODEM_QRTR_RX_IOCTL: {
        QCOM_MODEM_RX_REQ *req = NULL;
        QCOM_MODEM_QRTR_RX_REP *rep = NULL;
        ULONG timeout_ms = 250u;
        ULONG filter_port = 0u;
        if (in_len >= sizeof(*req) && NT_SUCCESS(WdfRequestRetrieveInputBuffer(request, sizeof(*req), (PVOID *)&req, NULL))) {
            timeout_ms = req->TimeoutMs;
            filter_port = req->Reserved;
        }
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*rep), (PVOID *)&rep, NULL);
        if (NT_SUCCESS(status)) {
            status = QcomModemQrtrRecv(timeout_ms, filter_port, rep);
            if (NT_SUCCESS(status)) info = sizeof(*rep);
        }
        break;
    }
    case QCOM_MODEM_RMTFS_INFO_IOCTL: {
        QCOM_MODEM_RMTFS_INFO *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            QcomMpssGetRmtfsInfo(out_buf);
            info = sizeof(*out_buf);
        }
        break;
    }
    case QCOM_MODEM_RMTFS_READ_IOCTL: {
        QCOM_MODEM_RMTFS_READ_REQ *req = NULL;
        UCHAR *out_buf = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*req), (PVOID *)&req, NULL);
        if (NT_SUCCESS(status)) {
             
            ULONG rmtfs_off = req->Offset;
            ULONG rmtfs_len = req->Length;
            if (rmtfs_len == 0 || rmtfs_len > QCOM_MODEM_MAX_RMTFS_IO || out_len < rmtfs_len) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                status = WdfRequestRetrieveOutputBuffer(request, rmtfs_len, (PVOID *)&out_buf, NULL);
                if (NT_SUCCESS(status)) {
                    status = QcomMpssRmtfsRead(rmtfs_off, out_buf, rmtfs_len);
                    if (NT_SUCCESS(status)) info = rmtfs_len;
                }
            }
        }
        break;
    }
    case QCOM_MODEM_RMTFS_WRITE_IOCTL: {
        QCOM_MODEM_RMTFS_WRITE_REQ *req = NULL;
        size_t hdr_off = FIELD_OFFSET(QCOM_MODEM_RMTFS_WRITE_REQ, Data);
        if (in_len <= hdr_off) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = WdfRequestRetrieveInputBuffer(request, in_len, (PVOID *)&req, NULL);
        if (NT_SUCCESS(status)) {
            if (req->Length == 0 || req->Length > QCOM_MODEM_MAX_RMTFS_IO ||
                in_len - hdr_off < req->Length) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                status = QcomMpssRmtfsWrite(req->Offset, req->Data, req->Length);
                if (NT_SUCCESS(status)) info = req->Length;
            }
        }
        break;
    }
    case QCOM_MODEM_AT_TX_IOCTL: {
        UCHAR *in_buf = NULL;
        if (in_len == 0 || in_len > QCOM_MODEM_MAX_AT_BYTES) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = WdfRequestRetrieveInputBuffer(request, in_len, (PVOID *)&in_buf, NULL);
        if (NT_SUCCESS(status)) {
            status = QcomModemAtSend(in_buf, (ULONG)in_len);
            if (NT_SUCCESS(status)) info = in_len;
        }
        break;
    }
    case QCOM_MODEM_AT_RX_IOCTL: {
        QCOM_MODEM_RX_REQ *req = NULL;
        QCOM_MODEM_AT_RX_REP *rep = NULL;
        ULONG timeout_ms = 250u;
        if (in_len >= sizeof(*req) && NT_SUCCESS(WdfRequestRetrieveInputBuffer(request, sizeof(*req), (PVOID *)&req, NULL))) {
            timeout_ms = req->TimeoutMs;
        }
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*rep), (PVOID *)&rep, NULL);
        if (NT_SUCCESS(status)) {
            status = QcomModemAtRecv(timeout_ms, rep);
            if (NT_SUCCESS(status)) info = sizeof(*rep);
        }
        break;
    }
    case QCOM_MODEM_DUMP_SMEM_IOCTL: {
        QCOM_MODEM_SMEM_DUMP *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            QcomModemDumpSmem(out_buf);
            info = sizeof(*out_buf);
        }
        break;
    }
    case QCOM_MODEM_IPA_START_IOCTL: {
        QCOM_MODEM_IPA_STATUS *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            (VOID)QcomIpaStart(out_buf);
            info = sizeof(*out_buf);
            status = STATUS_SUCCESS;  
        }
        break;
    }
    case QCOM_MODEM_IPA_ENABLE_DATA_IOCTL: {
        QCOM_MODEM_IPA_STATUS *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            (VOID)QcomIpaEnableData(out_buf);
            info = sizeof(*out_buf);
            status = STATUS_SUCCESS;
        }
        break;
    }
    case QCOM_MODEM_IPA_STATUS_IOCTL: {
        QCOM_MODEM_IPA_STATUS *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            QcomIpaGetStatus(out_buf);
            info = sizeof(*out_buf);
        }
        break;
    }
    case QCOM_MODEM_IPA_TX_IOCTL: {
        UCHAR *in_buf = NULL;
        if (in_len == 0 || in_len > QCOM_MODEM_MAX_IPA_TX) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = WdfRequestRetrieveInputBuffer(request, in_len, (PVOID *)&in_buf, NULL);
        if (NT_SUCCESS(status)) {
            status = QcomIpaTx(in_buf, (ULONG)in_len);
            if (NT_SUCCESS(status)) info = in_len;
        }
        break;
    }
    case QCOM_MODEM_IPA_RX_IOCTL: {
        QCOM_MODEM_RX_REQ *req = NULL;
        QCOM_MODEM_IPA_RX_REP *rep = NULL;
        ULONG timeout_ms = 250u;
        if (in_len >= sizeof(*req) && NT_SUCCESS(WdfRequestRetrieveInputBuffer(request, sizeof(*req), (PVOID *)&req, NULL))) {
            timeout_ms = req->TimeoutMs;
        }
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*rep), (PVOID *)&rep, NULL);
        if (NT_SUCCESS(status)) {
            status = QcomIpaRx(timeout_ms, rep);
            if (NT_SUCCESS(status)) info = sizeof(*rep);
        }
        break;
    }
    case QCOM_MODEM_QTEE_INIT_IOCTL: {
        QCOM_MODEM_QTEE_INFO *out_buf = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
        if (NT_SUCCESS(status)) {
            (VOID)QcomQteeInit(out_buf);
            info = sizeof(*out_buf);
            status = STATUS_SUCCESS;
        }
        break;
    }
    case QCOM_MODEM_QTEE_INVOKE_IOCTL: {
        QCOM_MODEM_QTEE_INVOKE_REQ *in_buf = NULL;
        QCOM_MODEM_QTEE_INVOKE_REP *out_buf = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in_buf), (PVOID *)&in_buf, NULL);
        if (NT_SUCCESS(status)) {
            QCOM_MODEM_QTEE_INVOKE_REQ *req_copy = (QCOM_MODEM_QTEE_INVOKE_REQ *)
                ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*req_copy), 'eetQ');
            if (!req_copy) {
                status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            RtlCopyMemory(req_copy, in_buf, sizeof(*req_copy));
            status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
            if (NT_SUCCESS(status)) {
                (VOID)QcomQteeInvoke(req_copy, out_buf);
                info = sizeof(*out_buf);
                status = STATUS_SUCCESS;
            }
            ExFreePoolWithTag(req_copy, 'eetQ');
        }
        break;
    }
    case QCOM_MODEM_QTEE_LISTENER_IOCTL: {
        QCOM_MODEM_QTEE_LISTENER_REQ *in_buf = NULL;
        QCOM_MODEM_QTEE_LISTENER_REP *out_buf = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in_buf), (PVOID *)&in_buf, NULL);
        if (NT_SUCCESS(status)) {
            QCOM_MODEM_QTEE_LISTENER_REQ req_copy = *in_buf;
            status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out_buf), (PVOID *)&out_buf, NULL);
            if (NT_SUCCESS(status)) {
                (VOID)QcomQteeListenerCreate(&req_copy, out_buf);
                info = sizeof(*out_buf);
                status = STATUS_SUCCESS;
            }
        }
        break;
    }
    case QCOM_MODEM_QTEE_CB_WAIT_IOCTL: {
        QCOM_MODEM_RX_REQ *req = NULL;
        QCOM_MODEM_QTEE_CB_EVENT *ev = NULL;
        ULONG timeout_ms = 500u;
        if (in_len >= sizeof(*req) && NT_SUCCESS(WdfRequestRetrieveInputBuffer(request, sizeof(*req), (PVOID *)&req, NULL))) {
            timeout_ms = req->TimeoutMs;
        }
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*ev), (PVOID *)&ev, NULL);
        if (NT_SUCCESS(status)) {
            status = QcomQteeCbWait(timeout_ms, ev);
            if (NT_SUCCESS(status)) info = sizeof(*ev);
        }
        break;
    }
    case QCOM_MODEM_QTEE_CB_REPLY_IOCTL: {
        QCOM_MODEM_QTEE_CB_REPLY *in_buf = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in_buf), (PVOID *)&in_buf, NULL);
        if (NT_SUCCESS(status)) {
            status = QcomQteeCbReply(in_buf);
            if (NT_SUCCESS(status)) info = sizeof(*in_buf);
        }
        break;
    }
    case QCOM_MODEM_QTEE_SHM_READ_IOCTL: {
        QCOM_MODEM_QTEE_SHM_READ_REQ *req = NULL;
        UCHAR *out_buf = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*req), (PVOID *)&req, NULL);
        if (NT_SUCCESS(status)) {
            ULONG slot = req->ShmSlot;
            ULONG off = req->Offset;
            ULONG len = req->Length;
            if (len == 0 || len > QCOM_MODEM_QTEE_MAX_SHM_IO || out_len < len) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                status = WdfRequestRetrieveOutputBuffer(request, len, (PVOID *)&out_buf, NULL);
                if (NT_SUCCESS(status)) {
                    status = QcomQteeShmRead(slot, off, out_buf, len);
                    if (NT_SUCCESS(status)) info = len;
                }
            }
        }
        break;
    }
    case QCOM_MODEM_QTEE_SHM_WRITE_IOCTL: {
        QCOM_MODEM_QTEE_SHM_WRITE_REQ *req = NULL;
        size_t hdr_off = FIELD_OFFSET(QCOM_MODEM_QTEE_SHM_WRITE_REQ, Data);
        if (in_len <= hdr_off) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        status = WdfRequestRetrieveInputBuffer(request, in_len, (PVOID *)&req, NULL);
        if (NT_SUCCESS(status)) {
            if (req->Length == 0 || req->Length > QCOM_MODEM_QTEE_MAX_SHM_IO ||
                in_len - hdr_off < req->Length) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                status = QcomQteeShmWrite(req->ShmSlot, req->Offset, req->Data, req->Length);
                if (NT_SUCCESS(status)) info = req->Length;
            }
        }
        break;
    }
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    WdfRequestCompleteWithInformation(request, status, info);
}

static NTSTATUS ModemD0Entry(WDFDEVICE device, WDF_POWER_DEVICE_STATE previous) {
    UNREFERENCED_PARAMETER(previous);
    MODEM_DEVICE_CONTEXT *ctx = ModemContext(device);
     
    QcomIpaSetDevice(device);
    ctx->Active = 1u;
    return STATUS_SUCCESS;
}

static NTSTATUS ModemD0Exit(WDFDEVICE device, WDF_POWER_DEVICE_STATE target) {
    UNREFERENCED_PARAMETER(target);
    MODEM_DEVICE_CONTEXT *ctx = ModemContext(device);
    ctx->Active = 0u;
    QcomIpaStop();
    QcomModemTransportStop();
    return STATUS_SUCCESS;
}

static VOID ModemCleanup(WDFOBJECT object) {
    UNREFERENCED_PARAMETER(object);
    QcomQteeCleanup();
    QcomIpaStop();
    QcomModemTransportStop();
    QcomMpssCleanup();
}

static NTSTATUS ModemDeviceAdd(WDFDRIVER driver, PWDFDEVICE_INIT init) {
    UNREFERENCED_PARAMETER(driver);
    DECLARE_CONST_UNICODE_STRING(dev_name, L"\\Device\\QcomModem");
    DECLARE_CONST_UNICODE_STRING(sym_name, L"\\DosDevices\\QcomModem");

    NTSTATUS st = WdfDeviceInitAssignName(init, &dev_name);
    if (!NT_SUCCESS(st)) return st;

    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceD0Entry = ModemD0Entry;
    pnp.EvtDeviceD0Exit = ModemD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, MODEM_DEVICE_CONTEXT);
    attrs.ExecutionLevel = WdfExecutionLevelPassive;
    attrs.EvtCleanupCallback = ModemCleanup;

    WDFDEVICE device = NULL;
    st = WdfDeviceCreate(&init, &attrs, &device);
    if (!NT_SUCCESS(st)) return st;

    st = WdfDeviceCreateSymbolicLink(device, &sym_name);
    if (!NT_SUCCESS(st)) return st;

    WDF_IO_QUEUE_CONFIG qcfg;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qcfg, WdfIoQueueDispatchParallel);
    qcfg.PowerManaged = WdfFalse;
    qcfg.EvtIoDeviceControl = ModemIoControl;
    return WdfIoQueueCreate(device, &qcfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path) {
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, ModemDeviceAdd);
    config.DriverPoolTag = 'MdaD';
    return WdfDriverCreate(driver, path, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

