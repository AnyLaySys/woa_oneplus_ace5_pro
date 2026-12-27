
#ifndef D12_VKD3D_H
#define D12_VKD3D_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct BackendDevice BackendDevice;
typedef struct BackendQueue BackendQueue;
typedef struct BackendAllocator BackendAllocator;
typedef struct BackendCmdList BackendCmdList;
typedef struct BackendHeap BackendHeap;
typedef struct BackendResource BackendResource;
typedef struct BackendDescHeap BackendDescHeap;
typedef struct BackendRootSig BackendRootSig;
typedef struct BackendPso BackendPso;
typedef struct BackendFence BackendFence;
typedef struct BackendQueryHeap BackendQueryHeap;
typedef struct BackendCmdSig BackendCmdSig;
typedef struct BackendPipeLib BackendPipeLib;
enum { CL_TYPE_DIRECT = 0, CL_TYPE_BUNDLE = 1, CL_TYPE_COMPUTE = 2, CL_TYPE_COPY = 3 };
typedef struct HeapDesc {
  uint64_t sizeBytes;
  uint64_t alignment;
  uint32_t ddiMemoryPool;
  uint32_t ddiCpuPageProperty;
  uint32_t ddiHeapFlags;
  uint32_t isPrimary;
} HeapDesc;
typedef struct ClearValue {
  uint32_t valid;
  uint32_t format;
  uint32_t isDepth;
  float color[4];
  float depth;
  uint8_t stencil;
} ClearValue;
typedef struct ResourceDesc {
  uint32_t dimension;
  uint64_t alignment;
  uint64_t width;
  uint32_t height;
  uint16_t depthOrArray;
  uint16_t mipLevels;
  uint32_t format;
  uint32_t sampleCount;
  uint32_t sampleQuality;
  uint32_t layout;
  uint32_t d3d12Flags;
  uint32_t initialState;
} ResourceDesc;
typedef struct InputElement {
  uint32_t inputSlot;
  uint32_t alignedByteOffset;
  uint32_t format;
  uint32_t inputSlotClass;
  uint32_t instanceDataStepRate;
  uint32_t inputRegister;
} InputElement;
typedef struct RtBlend {
  uint32_t blendEnable;
  uint32_t logicOpEnable;
  uint32_t srcBlend;
  uint32_t destBlend;
  uint32_t blendOp;
  uint32_t srcBlendAlpha;
  uint32_t destBlendAlpha;
  uint32_t blendOpAlpha;
  uint32_t logicOp;
  uint8_t writeMask;
} RtBlend;
typedef struct BlendDesc {
  uint32_t alphaToCoverage;
  uint32_t independentBlend;
  RtBlend rt[8];
} BlendDesc;
typedef struct DepthStencilOp {
  uint32_t failOp;
  uint32_t depthFailOp;
  uint32_t passOp;
  uint32_t func;
  uint8_t stencilReadMask;
  uint8_t stencilWriteMask;
} DepthStencilOp;
typedef struct DepthStencilDesc {
  uint32_t depthEnable;
  uint32_t depthWriteMask;
  uint32_t depthFunc;
  uint32_t stencilEnable;
  uint8_t stencilReadMask;
  uint8_t stencilWriteMask;
  DepthStencilOp frontFace;
  DepthStencilOp backFace;
  uint32_t depthBoundsTestEnable;
  uint32_t hasSeparateMasks;
} DepthStencilDesc;
typedef struct RasterizerDesc {
  uint32_t fillMode;
  uint32_t cullMode;
  uint32_t frontCounterClockwise;
  int32_t depthBias;
  float depthBiasClamp;
  float slopeScaledDepthBias;
  uint32_t depthClipEnable;
  uint32_t multisampleEnable;
  uint32_t antialiasedLineEnable;
  uint32_t forcedSampleCount;
  uint32_t conservativeRaster;
} RasterizerDesc;
typedef struct SoDeclEntry {
  uint32_t stream;
  const char *semanticName;
  uint32_t semanticIndex;
  uint8_t startComponent;
  uint8_t componentCount;
  uint8_t outputSlot;
} SoDeclEntry;
typedef struct StreamOutputDesc {
  const SoDeclEntry *entries;
  uint32_t numEntries;
  const uint32_t *bufferStrides;
  uint32_t numStrides;
  uint32_t rasterizedStream;
} StreamOutputDesc;
typedef struct ShaderBytecode {
  const void *code;
  size_t size;
} ShaderBytecode;
typedef struct ViewInstanceLoc {
  uint32_t viewportArrayIndex;
  uint32_t renderTargetArrayIndex;
} ViewInstanceLoc;
typedef struct GraphicsPsoDesc {
  BackendRootSig *rootSig;
  ShaderBytecode vs;
  ShaderBytecode ps;
  ShaderBytecode ds;
  ShaderBytecode hs;
  ShaderBytecode gs;
  StreamOutputDesc so;
  BlendDesc blend;
  uint32_t sampleMask;
  RasterizerDesc rasterizer;
  DepthStencilDesc depthStencil;
  const InputElement *inputElements;
  uint32_t numInputElements;
  uint32_t ibStripCutValue;
  uint32_t primitiveTopologyType;
  uint32_t numRenderTargets;
  uint32_t rtvFormats[8];
  uint32_t dsvFormat;
  uint32_t sampleCount;
  uint32_t sampleQuality;
  uint32_t viewInstanceCount;
  const ViewInstanceLoc *viewInstanceLocs;
  uint32_t viewInstancingFlags;
} GraphicsPsoDesc;
typedef struct DescRange {
  uint32_t rangeType;
  uint32_t numDescriptors;
  uint32_t baseShaderRegister;
  uint32_t registerSpace;
  uint32_t flags;
  uint32_t offsetInDescriptorsFromTableStart;
} DescRange;
typedef struct RootParam {
  uint32_t parameterType;
  uint32_t shaderVisibility;
  uint32_t numRanges;
  const DescRange *ranges;
  uint32_t shaderRegister;
  uint32_t registerSpace;
  uint32_t num32BitValues;
  uint32_t descriptorFlags;
} RootParam;
typedef struct StaticSampler {
  uint32_t filter;
  uint32_t addressU;
  uint32_t addressV;
  uint32_t addressW;
  float mipLODBias;
  uint32_t maxAnisotropy;
  uint32_t comparisonFunc;
  uint32_t borderColor;
  float minLOD;
  float maxLOD;
  uint32_t shaderRegister;
  uint32_t registerSpace;
  uint32_t shaderVisibility;
} StaticSampler;
typedef struct RootSigDesc {
  uint32_t numParameters;
  const RootParam *parameters;
  uint32_t numStaticSamplers;
  const StaticSampler *staticSamplers;
  uint32_t flags;
} RootSigDesc;
typedef struct SrvDesc {
  uint32_t format;
  uint32_t ddiDim;
  uint32_t shader4Mapping;
  uint32_t isMultisample;
  uint32_t isArray;
  uint64_t firstElement;
  uint32_t numElements;
  uint32_t structStride;
  uint32_t bufFlags;
  uint32_t mostDetailedMip;
  uint32_t mipLevels;
  uint32_t firstArraySlice;
  uint32_t arraySize;
  uint32_t planeSlice;
  float minLODClamp;
} SrvDesc;
typedef struct UavDesc {
  uint32_t format;
  uint32_t ddiDim;
  uint32_t isArray;
  BackendResource *counterRes;
  uint64_t firstElement;
  uint32_t numElements;
  uint32_t structStride;
  uint64_t counterOffsetBytes;
  uint32_t bufFlags;
  uint32_t mipSlice;
  uint32_t firstArrayOrW;
  uint32_t arrayOrWSize;
  uint32_t planeSlice;
} UavDesc;
typedef struct RtvDesc {
  uint32_t format;
  uint32_t ddiDim;
  uint32_t isMultisample;
  uint32_t isArray;
  uint64_t firstElement;
  uint32_t numElements;
  uint32_t mipSlice;
  uint32_t firstArrayOrW;
  uint32_t arrayOrWSize;
  uint32_t planeSlice;
} RtvDesc;
typedef struct DsvDesc {
  uint32_t format;
  uint32_t ddiDim;
  uint32_t isMultisample;
  uint32_t isArray;
  uint32_t flags;
  uint32_t mipSlice;
  uint32_t firstArraySlice;
  uint32_t arraySize;
} DsvDesc;
typedef struct SamplerDesc {
  uint32_t filter;
  uint32_t addressU;
  uint32_t addressV;
  uint32_t addressW;
  float mipLODBias;
  uint32_t maxAnisotropy;
  uint32_t comparisonFunc;
  float borderColor[4];
  float minLOD;
  float maxLOD;
  uint32_t flags;
} SamplerDesc;
typedef struct Barrier {
  uint32_t type;
  uint32_t flags;
  BackendResource *res;
  BackendResource *beforeRes;
  uint32_t subresource;
  uint32_t stateBefore;
  uint32_t stateAfter;
} Barrier;
typedef struct TexCopyLoc {
  BackendResource *res;
  uint32_t isSubresourceIndex;
  uint32_t subresourceIndex;
  uint64_t placedOffset;
  uint32_t format;
  uint32_t width;
  uint32_t height;
  uint32_t depth;
  uint32_t rowPitch;
} TexCopyLoc;
typedef struct Box {
  uint32_t left, top, front, right, bottom, back;
} Box;
typedef struct Rect {
  int32_t left, top, right, bottom;
} Rect;
typedef struct Viewport {
  float topLeftX, topLeftY, width, height, minDepth, maxDepth;
} Viewport;
typedef struct VertexBufferView {
  uint64_t bufferLocation;
  uint32_t sizeInBytes;
  uint32_t strideInBytes;
} VertexBufferView;
typedef struct StreamOutputView {
  uint64_t bufferLocation;
  uint64_t sizeInBytes;
  uint64_t bufferFilledSizeLocation;
} StreamOutputView;
typedef struct IndirectArgDesc {
  uint32_t type;
  uint32_t slotOrParam;
  uint32_t destOffset32;
  uint32_t num32BitValues;
} IndirectArgDesc;
typedef struct TileCoord {
  uint32_t x, y, z, subresource;
} TileCoord;
typedef struct TileRegionSize {
  uint32_t numTiles;
  uint32_t useBox;
  uint32_t width;
  uint16_t height;
  uint16_t depth;
} TileRegionSize;

BackendDevice *BackendDeviceCreate(void);
void BackendDeviceDestroy(BackendDevice *dev);

int BackendCheckFormatSupport(BackendDevice *dev, uint32_t dxgiFormat, uint32_t *outSupport1, uint32_t *outSupport2);
int BackendCheckMsaaQualityLevels(BackendDevice *dev, uint32_t dxgiFormat, uint32_t sampleCount, uint32_t flags, uint32_t *outNumQualityLevels);
void BackendDeviceGetResAllocInfo(BackendDevice *dev, const ResourceDesc *desc, uint64_t *outSize, uint64_t *outAlign);
void BackendResGetAllocInfo(BackendDevice *dev, BackendResource *res, uint64_t *outSize, uint64_t *outAlign);
BackendQueue *BackendQueueCreate(BackendDevice *dev, uint32_t clType);
void BackendQueueDestroy(BackendQueue *q);
void BackendQueueExecute(BackendQueue *q, uint32_t count, BackendCmdList **lists);
void BackendQueueSignal(BackendQueue *q, BackendFence *f, uint64_t val, int hasReadbackHeaps);
void BackendQueueWait(BackendQueue *q, BackendFence *f, uint64_t val);
int BackendQueueSignalAsync(BackendQueue *q, BackendFence *f, uint64_t val);
int BackendQueueWaitAsync(BackendQueue *q, BackendFence *f, uint64_t val);
void BackendQueueUpdateTileMappings(BackendQueue *q, BackendResource *res, uint32_t numRegions, const TileCoord *coords,
                                    const TileRegionSize *sizes, BackendHeap *heap, uint32_t numRanges, const uint32_t *rangeFlags,
                                    const uint32_t *heapOffsets, const uint32_t *tileCounts, uint32_t flags);
void BackendQueueCopyTileMappings(BackendQueue *q, BackendResource *dst, const TileCoord *dstCoord, BackendResource *src, const TileCoord *srcCoord,
                                  const TileRegionSize *size, uint32_t flags);
BackendAllocator *BackendAllocatorCreate(BackendDevice *dev, uint32_t clType);
void BackendAllocatorDestroy(BackendAllocator *a);
void BackendAllocatorReset(BackendDevice *dev, BackendAllocator *a);
BackendCmdList *BackendCmdListCreate(BackendDevice *dev, uint32_t clType);
void BackendCmdListDestroy(BackendCmdList *cl);
int BackendCmdListReset(BackendCmdList *cl, BackendAllocator *alloc, BackendPso *pso);
int BackendCmdListClose(BackendCmdList *cl);
BackendFence *BackendFenceCreate(BackendDevice *dev, uint64_t initialVal);
void BackendFenceDestroy(BackendFence *f);
void BackendFenceWaitCpu(BackendFence *f, uint64_t val);
uint64_t BackendFenceGetCompletedValue(BackendFence *f);
int BackendFenceSignalCpu(BackendFence *f, uint64_t val);
int BackendFenceSetEvent(BackendFence *f, uint64_t val, void *win32Event);
int BackendResidency(BackendHeap *heap, BackendResource *resource, int resident);
int BackendPriority(BackendResource *resource, uint32_t priority);
void BackendReapRetired(BackendDevice *dev, int forceDrain);
void BackendDeviceWaitIdle(BackendDevice *dev);
BackendHeap *BackendHeapCreate(BackendDevice *dev, const HeapDesc *desc, int32_t *error);
void BackendHeapDestroy(BackendHeap *hp);
void *BackendHeapGetCpuPtr(BackendHeap *hp);
BackendResource *BackendResCreateCommitted(BackendDevice *dev, const HeapDesc *hpDesc, const ResourceDesc *resDesc, const ClearValue *clearVal, int32_t *error);
BackendResource *BackendResCreatePlaced(BackendDevice *dev, BackendHeap *hp, uint64_t heapOffset, const ResourceDesc *resDesc,
                                        const ClearValue *clearVal, int32_t *error);
BackendResource *BackendResCreateReserved(BackendDevice *dev, const ResourceDesc *resDesc, const ClearValue *clearVal, int32_t *error);
BackendResource *ImportImage(BackendDevice *dev, const ResourceDesc *resDesc, uint64_t address, uint32_t *pitch, uint64_t *size, int opened);
void BackendResDestroy(BackendResource *res);
uint64_t BackendResGetGpuVa(BackendResource *res);
void *BackendResGetCpuPtr(BackendResource *res);
int BackendResMap(BackendResource *res, uint32_t subresource, void **outPtr);
void BackendResUnmap(BackendResource *res, uint32_t subresource);
void *BackendResAcquireCpuPtr(BackendResource *res);
int BackendResGetSubresourceLayout(BackendResource *res, uint32_t subresource, uint64_t *outOffset, uint32_t *outRowPitch, uint32_t *outDepthPitch);
int BackendResFlushCpuWrites(BackendResource *res);
void BackendResGetMipPacking(BackendDevice *dev, BackendResource *res, uint32_t *outNumPackedMips, uint32_t *outNumTilesForPackedMips);
uint32_t BackendGetDescIncrement(BackendDevice *dev, uint32_t type);
BackendDescHeap *BackendDescHeapCreate(BackendDevice *dev, uint32_t type, uint32_t numDescs, uint32_t shaderVisible, uint64_t *outCpuStart,
                                       uint64_t *outGpuStart, int32_t *error);
void BackendDescHeapDestroy(BackendDescHeap *dh);
void BackendCreateCbv(BackendDevice *dev, uint64_t gpuVa, uint32_t sizeBytes, uint64_t dstCpu);
void BackendCreateSrv(BackendDevice *dev, BackendResource *res, const SrvDesc *desc, uint64_t dstCpu);
void BackendCreateUav(BackendDevice *dev, BackendResource *res, const UavDesc *desc, uint64_t dstCpu);
void BackendCreateRtv(BackendDevice *dev, BackendResource *res, const RtvDesc *desc, uint64_t dstCpu);
void BackendCreateDsv(BackendDevice *dev, BackendResource *res, const DsvDesc *desc, uint64_t dstCpu);
void BackendCreateSampler(BackendDevice *dev, const SamplerDesc *desc, uint64_t dstCpu, int extended);
void BackendCopyDescriptors(BackendDevice *dev, uint32_t numDst, const uint64_t *dstStarts, const uint32_t *dstSizes, uint32_t numSrc,
                            const uint64_t *srcStarts, const uint32_t *srcSizes, uint32_t heapType);
void BackendCopyDescriptorsSimple(BackendDevice *dev, uint32_t count, uint64_t dstStart, uint64_t srcStart, uint32_t heapType);
BackendRootSig *BackendRootSigCreate(BackendDevice *dev, const RootSigDesc *desc);
void BackendRootSigDestroy(BackendRootSig *rs);
BackendPso *BackendGraphicsPsoCreate(BackendDevice *dev, const GraphicsPsoDesc *desc);
BackendPso *BackendComputePsoCreate(BackendDevice *dev, BackendRootSig *rs, ShaderBytecode cs);
void BackendPsoDestroy(BackendPso *pso);
BackendPipeLib *BackendPipeLibCreate(BackendDevice *dev, const void *blob, size_t blobSize, int32_t *outHr);
void BackendPipeLibDestroy(BackendPipeLib *lib);
int32_t BackendPipeLibStore(BackendPipeLib *lib, const uint16_t *nameUtf16, BackendPso *pso);
size_t BackendPipeLibGetSerializedSize(BackendPipeLib *lib);
int32_t BackendPipeLibSerialize(BackendPipeLib *lib, void *outBuf, size_t bufSize);
BackendPso *BackendPipeLibLoadGraphicsPso(BackendDevice *dev, BackendPipeLib *lib, const uint16_t *nameUtf16, const GraphicsPsoDesc *desc,
                                          int32_t *outHr);
BackendPso *BackendPipeLibLoadComputePso(BackendDevice *dev, BackendPipeLib *lib, const uint16_t *nameUtf16, BackendRootSig *rs, ShaderBytecode cs,
                                         int32_t *outHr);
BackendQueryHeap *BackendQueryHeapCreate(BackendDevice *dev, uint32_t type, uint32_t count);
void BackendQueryHeapDestroy(BackendQueryHeap *qh);
BackendCmdSig *BackendCmdSigCreate(BackendDevice *dev, uint32_t byteStride, uint32_t numArgs, const IndirectArgDesc *args, BackendRootSig *rs);
void BackendCmdSigDestroy(BackendCmdSig *cs);
void BackendCmdDraw(BackendCmdList *cl, uint32_t vtxCnt, uint32_t instCnt, uint32_t startVtx, uint32_t startInst);
void BackendCmdDrawIndexed(BackendCmdList *cl, uint32_t idxCnt, uint32_t instCnt, uint32_t startIdx, int32_t baseVtx, uint32_t startInst);
void BackendCmdDispatch(BackendCmdList *cl, uint32_t gx, uint32_t gy, uint32_t gz);
void BackendCmdCopyBufferRegion(BackendCmdList *cl, BackendResource *dst, uint64_t dstOff, BackendResource *src, uint64_t srcOff,
                                uint64_t numBytes);
int BackendBlt(BackendCmdList *cl, BackendResource *dst, uint32_t ds, const Rect *dr, BackendResource *src, uint32_t ss, const Rect *sr, uint32_t rotation);
void BackendCmdCopyTextureRegion(BackendCmdList *cl, const TexCopyLoc *dst, uint32_t dx, uint32_t dy, uint32_t dz, const TexCopyLoc *src,
                                 const Box *srcBox);
void BackendCmdCopyResource(BackendCmdList *cl, BackendResource *dst, BackendResource *src);
void BackendCmdCopyTiles(BackendCmdList *cl, BackendResource *tiledRes, const TileCoord *coord, const TileRegionSize *size, BackendResource *buf,
                         uint64_t bufOff, uint32_t flags);
void BackendCmdResolveSubresource(BackendCmdList *cl, BackendResource *dst, uint32_t dstSub, BackendResource *src, uint32_t srcSub,
                                  uint32_t format);
void BackendCmdResolveSubresourceRegion(BackendCmdList *cl, BackendResource *dst, uint32_t dstSub, uint32_t dstX, uint32_t dstY,
                                        BackendResource *src, uint32_t srcSub, const Rect *srcRect, uint32_t format, uint32_t mode);
void BackendCmdClearRtv(BackendCmdList *cl, uint64_t rtvCpu, const float color[4], uint32_t numRects, const Rect *rects);
void BackendCmdClearDsv(BackendCmdList *cl, uint64_t dsvCpu, uint32_t clearFlags, float depth, uint8_t stencil, uint32_t numRects,
                        const Rect *rects);
void BackendCmdClearUavUint(BackendCmdList *cl, uint64_t gpuH, uint64_t cpuH, BackendResource *res, const uint32_t vals[4], uint32_t numRects,
                            const Rect *rects);
void BackendCmdClearUavFloat(BackendCmdList *cl, uint64_t gpuH, uint64_t cpuH, BackendResource *res, const float vals[4], uint32_t numRects,
                             const Rect *rects);
void BackendCmdDiscardResource(BackendCmdList *cl, BackendResource *res, uint32_t numRects, const Rect *rects, uint32_t firstSub, uint32_t numSubs,
                               int hasRegion);
void BackendCmdResourceBarrier(BackendCmdList *cl, uint32_t count, const Barrier *barriers);
void BackendCmdExecuteBundle(BackendCmdList *cl, BackendCmdList *bundle);
void BackendCmdExecuteIndirect(BackendCmdList *cl, BackendCmdSig *sig, uint32_t maxCount, BackendResource *argBuf, uint64_t argOff,
                               BackendResource *cntBuf, uint64_t cntOff);
void BackendCmdBeginQuery(BackendCmdList *cl, BackendQueryHeap *qh, uint32_t type, uint32_t idx);
void BackendCmdEndQuery(BackendCmdList *cl, BackendQueryHeap *qh, uint32_t type, uint32_t idx);
void BackendCmdResolveQueryData(BackendCmdList *cl, BackendQueryHeap *qh, uint32_t type, uint32_t startIdx, uint32_t numQueries,
                                BackendResource *dst, uint64_t dstOff);
void BackendCmdSetPredication(BackendCmdList *cl, BackendResource *buf, uint64_t offset, uint32_t op);
void BackendCmdSetTopology(BackendCmdList *cl, uint32_t topo);
void BackendCmdSetViewports(BackendCmdList *cl, uint32_t count, const Viewport *vps);
void BackendCmdSetScissors(BackendCmdList *cl, uint32_t count, const Rect *rects);
void BackendCmdSetBlendFactor(BackendCmdList *cl, const float factor[4]);
void BackendCmdSetStencilRef(BackendCmdList *cl, uint32_t ref);
void BackendCmdSetFrontAndBackStencilRef(BackendCmdList *cl, uint32_t frontRef, uint32_t backRef);
void BackendCmdSetDepthBounds(BackendCmdList *cl, float minD, float maxD);
void BackendCmdSetSamplePositions(BackendCmdList *cl, uint32_t numSamples, uint32_t numPixels, const int8_t *xyPairs);
void BackendCmdSetViewInstanceMask(BackendCmdList *cl, uint32_t mask);
void BackendCmdWriteBufferImmediate(BackendCmdList *cl, uint32_t count, const uint64_t *dests, const uint32_t *vals, const uint32_t *modes);
void BackendCmdSetPso(BackendCmdList *cl, BackendPso *pso);
void BackendCmdSetDescriptorHeaps(BackendCmdList *cl, uint32_t count, BackendDescHeap **heaps);
void BackendCmdSetRootSig(BackendCmdList *cl, int isCompute, BackendRootSig *rs);
void BackendCmdSetRootDescTable(BackendCmdList *cl, int isCompute, uint32_t idx, uint64_t gpuHandle);
void BackendCmdSetRoot32BitConst(BackendCmdList *cl, int isCompute, uint32_t idx, uint32_t val, uint32_t off);
void BackendCmdSetRoot32BitConsts(BackendCmdList *cl, int isCompute, uint32_t idx, uint32_t num, const void *data, uint32_t off);
void BackendCmdSetRootCbv(BackendCmdList *cl, int isCompute, uint32_t idx, uint64_t va);
void BackendCmdSetRootSrv(BackendCmdList *cl, int isCompute, uint32_t idx, uint64_t va);
void BackendCmdSetRootUav(BackendCmdList *cl, int isCompute, uint32_t idx, uint64_t va);
void BackendCmdSetIndexBuffer(BackendCmdList *cl, uint64_t va, uint32_t sizeBytes, uint32_t format, int valid);
void BackendCmdSetVertexBuffers(BackendCmdList *cl, uint32_t startSlot, uint32_t numViews, const VertexBufferView *views);
void BackendCmdSetSoTargets(BackendCmdList *cl, uint32_t startSlot, uint32_t numViews, const StreamOutputView *views);
void BackendCmdSetRenderTargets(BackendCmdList *cl, uint32_t numRtv, const uint64_t *rtvCpu, int singleHandle, uint64_t dsvCpu, int hasDsv);
void BackendCmdClearRootArguments(BackendCmdList *cl);

#ifdef __cplusplus
}
#endif
#endif
