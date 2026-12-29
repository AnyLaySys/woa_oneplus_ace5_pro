#define VKD3D_DBG_CHANNEL VKD3D_DBG_CHANNEL_API
#include "vkd3d_private.h"

void *vkd3d_wddm_heap_get_cpu_address(ID3D12Heap *iface) {
  struct d3d12_heap *heap = impl_from_ID3D12Heap(iface);
  if (!heap || !heap->allocation.cpu_address) return NULL;

  return void_ptr_offset(heap->allocation.cpu_address, heap->allocation.realignment_offset);
}

void *vkd3d_wddm_resource_get_cpu_address(ID3D12Resource *iface) {
  struct d3d12_resource *res = impl_from_ID3D12Resource(iface);
  if (!res || !d3d12_resource_is_cpu_accessible(res) || !res->mem.cpu_address) return NULL;
  return void_ptr_offset(res->mem.cpu_address, res->mem.realignment_offset);
}

HRESULT vkd3d_wddm_create_borrowed_image_resource(ID3D12Device *iface, const D3D12_RESOURCE_DESC *desc, VkImage vk_image, bool is_import,
                                                  D3D12_RESOURCE_STATES initial_state, ID3D12Resource **out_res) {
  D3D12_RESOURCE_DESC1 desc1;
  struct d3d12_resource *obj;
  HRESULT hr;
  if (!out_res) return E_INVALIDARG;
  *out_res = NULL;
  if (!iface || !desc || !vk_image) return E_INVALIDARG;
  d3d12_resource_promote_desc(desc, &desc1);
  hr = d3d12_resource_create_borrowed(impl_from_ID3D12Device((d3d12_device_iface *)iface), &desc1, (UINT64)vk_image, &obj);
  if (FAILED(hr)) return hr;
  obj->initial_state = initial_state;
  obj->initial_layout_transition = !is_import;
  *out_res = (ID3D12Resource *)&obj->ID3D12Resource_iface;
  return S_OK;
}

void vkd3d_wddm_device_get_vk_handles(ID3D12Device *iface, VkInstance *out_inst, VkPhysicalDevice *out_phys, VkDevice *out_dev,
                                      PFN_vkGetInstanceProcAddr *out_gipa, PFN_vkGetDeviceProcAddr *out_gdpa) {
  struct d3d12_device *dev = impl_from_ID3D12Device((d3d12_device_iface *)iface);
  if (!dev) return;
  if (out_inst) *out_inst = dev->vkd3d_instance ? dev->vkd3d_instance->vk_instance : VK_NULL_HANDLE;
  if (out_phys) *out_phys = dev->vk_physical_device;
  if (out_dev) *out_dev = dev->vk_device;
  if (out_gipa) *out_gipa = dev->vkd3d_instance ? dev->vkd3d_instance->vk_global_procs.vkGetInstanceProcAddr : NULL;
  if (out_gdpa) *out_gdpa = dev->vkd3d_instance ? dev->vkd3d_instance->vk_procs.vkGetDeviceProcAddr : NULL;
}
