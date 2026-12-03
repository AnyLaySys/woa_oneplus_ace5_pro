#pragma once
#include "abi.h"

#define QS_OK 0
#define QS_INVALID 1
#define QS_CONFLICT 2
#define QS_FULL 3
#define QS_IO 4
#define QS_TIMEOUT 5
#define QS_UNSUPPORTED 6

typedef struct {
    uint32_t token,tag,asid,count,slots[4],smrs[4],before[4],controls[4],saved[12],sctlr,policy;
    int owned,failed;
} QS_DOMAIN;
typedef struct {
    void *cookie;
    uint32_t (*read)(void *,uint32_t);
    void (*write)(void *,uint32_t,uint32_t);
    void (*tick)(void *);
    uint32_t id0,id1,id2,identity,generation;
    QS_DOMAIN domains[16];
} QS_CORE;

int QsInitialize(QS_CORE *core,uint64_t identity_table);
int QsExecute(QS_CORE *core,const QCOM_SMMU_REQUEST *request,QCOM_SMMU_REPLY *reply);
