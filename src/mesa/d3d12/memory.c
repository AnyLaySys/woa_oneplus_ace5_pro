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
  struct vkd3d_image_resource_create_info info;
  struct d3d12_resource *obj;
  ID3D12Resource *res = NULL;
  HRESULT hr;

  if (out_res) *out_res = NULL;
  if (!iface || !desc || vk_image == VK_NULL_HANDLE || !out_res) return E_INVALIDARG;

  memset(&info, 0, sizeof(info));
  info.vk_image = vk_image;
  info.desc = *desc;
  info.present_state = initial_state;

  hr = vkd3d_create_image_resource(iface, &info, &res);
  if (FAILED(hr) || !res) return FAILED(hr) ? hr : E_FAIL;

  obj = impl_from_ID3D12Resource(res);
  if (obj) {
    obj->initial_state = initial_state;
    obj->initial_layout_transition = is_import ? 0u : 1u;
  }
  *out_res = res;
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
