#pragma once

static NTSTATUS CamCdmRoute(CAM *c) {
    const QCOM_SMMU_STREAM streams[]={{0x1860,0}};QCOM_SMMU_REPLY reply;
    NTSTATUS status=CamSmmuRoute(c,' MDC',1,streams,&reply);
    if(!NT_SUCCESS(status))return status;
    c->IdentityBank=reply.bank;c->Trace.CommandRoute[0]=reply.slots[0];c->Trace.CommandRoute[1]=reply.control;
    c->Trace.CommandRoute[2]=CamRead(c->Base[CamSmmu],0x1000+reply.bank*4);
    c->Trace.CommandRoute[3]=CamRead(c->Base[CamSmmu],0x80000+reply.bank*4096);
    return STATUS_SUCCESS;
}
