#pragma once
#include "abi.h"

NTSYSAPI NTSTATUS NTAPI ZwWaitForSingleObject(HANDLE Handle,BOOLEAN Alertable,PLARGE_INTEGER Timeout);

static __inline NTSTATUS QcomSmmuCall(QCOM_SMMU_REQUEST *request,QCOM_SMMU_REPLY *reply) {
    RtlZeroMemory(reply,sizeof(*reply));
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    UNICODE_STRING name;RtlInitUnicodeString(&name,L"\\Device\\QcomSmmu");
    OBJECT_ATTRIBUTES attributes;InitializeObjectAttributes(&attributes,&name,OBJ_KERNEL_HANDLE|OBJ_CASE_INSENSITIVE,NULL,NULL);
    IO_STATUS_BLOCK io;HANDLE handle=NULL;
    NTSTATUS status=ZwCreateFile(&handle,GENERIC_READ|GENERIC_WRITE|SYNCHRONIZE,&attributes,&io,NULL,0,
        FILE_SHARE_READ|FILE_SHARE_WRITE,FILE_OPEN,FILE_SYNCHRONOUS_IO_NONALERT,NULL,0);
    if(!NT_SUCCESS(status))return status;
    request->size=sizeof(*request);request->version=QCOM_SMMU_VERSION;
    KeMemoryBarrier();
    status=ZwDeviceIoControlFile(handle,NULL,NULL,NULL,&io,QCOM_SMMU_IOCTL,request,sizeof(*request),reply,sizeof(*reply));
    if(status==STATUS_PENDING) { status=ZwWaitForSingleObject(handle,FALSE,NULL);if(NT_SUCCESS(status))status=io.Status; }
    if(NT_SUCCESS(status)&&(io.Information!=sizeof(*reply)||reply->size!=sizeof(*reply)||reply->version!=QCOM_SMMU_VERSION))
        status=STATUS_DEVICE_PROTOCOL_ERROR;
    if(NT_SUCCESS(status)) {
        switch(reply->result) {
        case 0:break;
        case 1:status=STATUS_INVALID_PARAMETER;break;
        case 2:status=STATUS_DEVICE_BUSY;break;
        case 3:status=STATUS_INSUFFICIENT_RESOURCES;break;
        case 5:status=STATUS_IO_TIMEOUT;break;
        case 6:status=STATUS_NOT_SUPPORTED;break;
        default:status=STATUS_IO_DEVICE_ERROR;break;
        }
    }
    ZwClose(handle);return status;
}

static __inline NTSTATUS QcomSmmuRoute(ULONG tag,ULONG count,const QCOM_SMMU_STREAM *streams,QCOM_SMMU_REPLY *reply) {
    if(!count||count>QCOM_SMMU_STREAMS)return STATUS_INVALID_PARAMETER;
    QCOM_SMMU_REQUEST request={0};request.operation=QCOM_SMMU_ROUTE;request.tag=tag;request.count=count;
    RtlCopyMemory(request.streams,streams,count*sizeof(*streams));return QcomSmmuCall(&request,reply);
}

static __inline NTSTATUS QcomSmmuCreatePolicy(ULONG tag,ULONGLONG table,ULONG count,const QCOM_SMMU_STREAM *streams,ULONG flags,QCOM_SMMU_REPLY *reply) {
    if(!count||count>QCOM_SMMU_STREAMS)return STATUS_INVALID_PARAMETER;
    QCOM_SMMU_REQUEST request={0};request.operation=QCOM_SMMU_CREATE;request.tag=tag;request.table=table;request.count=count;request.flags=flags;
    RtlCopyMemory(request.streams,streams,count*sizeof(*streams));return QcomSmmuCall(&request,reply);
}

static __inline NTSTATUS QcomSmmuCreate(ULONG tag,ULONGLONG table,ULONG count,const QCOM_SMMU_STREAM *streams,QCOM_SMMU_REPLY *reply) {
    return QcomSmmuCreatePolicy(tag,table,count,streams,0,reply);
}

static __inline NTSTATUS QcomSmmuDomain(ULONG tag,ULONG domain,ULONG operation,ULONG flags) {
    QCOM_SMMU_REQUEST request={0};QCOM_SMMU_REPLY reply;
    request.operation=operation;request.tag=tag;request.domain=domain;request.flags=flags;
    return QcomSmmuCall(&request,&reply);
}
