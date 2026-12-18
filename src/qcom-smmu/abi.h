#pragma once
#ifdef _KERNEL_MODE
typedef unsigned int uint32_t;
typedef unsigned __int64 uint64_t;
typedef unsigned char uint8_t;
#define UINT32_MAX 0xffffffffu
#else
#include <stdint.h>
#endif

#define QCOM_SMMU_VERSION 1u
#define QCOM_SMMU_IOCTL 0x0022a600u
#define QCOM_SMMU_ROUTE 1u
#define QCOM_SMMU_CREATE 2u
#define QCOM_SMMU_SYNC 3u
#define QCOM_SMMU_RELEASE 4u
#define QCOM_SMMU_CONTROL 5u
#define QCOM_SMMU_CHECK_QUP1 6u
#define QCOM_SMMU_STALL 1u
#define QCOM_SMMU_CLEAR_FAULT 2u
#define QCOM_SMMU_CAMERA_NATIVE 4u
#define QCOM_SMMU_CAMERA_NATIVE_TAG 0x464d4143u
#define QCOM_SMMU_STREAMS 4u
#define QCOM_SMMU_BANKS 16u

typedef struct { uint32_t id,mask; } QCOM_SMMU_STREAM;
typedef struct {
    uint32_t size,version,operation,tag,count,domain,flags,reserved;
    uint64_t table;
    QCOM_SMMU_STREAM streams[QCOM_SMMU_STREAMS];
} QCOM_SMMU_REQUEST;
typedef struct {
    uint32_t size,version,domain,bank,count,control,result,reserved;
    uint32_t slots[QCOM_SMMU_STREAMS];
} QCOM_SMMU_REPLY;
