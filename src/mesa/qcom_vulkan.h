#include <windows.h>
#include <wchar.h>

static HMODULE qcom_load_vulkan(void)
{
#ifdef _M_ARM64
    static const WCHAR dll[] = L"vulkan_freedreno.dll";
#else
    static const WCHAR dll[] = L"vulkan_freedreno_x64.dll";
#endif
    WCHAR path[MAX_PATH], *file;
    HMODULE module;
    DWORD length;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            dll, &module))
        return NULL;
    length = GetModuleFileNameW(module, path, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return NULL;
    file = wcsrchr(path, L'\\');
    if (!file || (size_t)(file + 1 - path) + ARRAYSIZE(dll) > MAX_PATH)
        return NULL;
    memcpy(file + 1, dll, sizeof(dll));
    return LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                      LOAD_LIBRARY_SEARCH_SYSTEM32);
}
