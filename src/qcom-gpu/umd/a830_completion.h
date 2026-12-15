#pragma once
#include <windows.h>

static __declspec(noinline) int a830_read_completion(const volatile A830_COMPLETION *page,A830_COMPLETION *out) {
    __try {
        if(!page)return 0;
        out->Generation=(ULONG)ReadAcquire((volatile LONG *)&page->Generation);
        out->Completed=(uint64_t)ReadAcquire64((volatile LONG64 *)&page->Completed);
        out->Submitted=page->Submitted;
        out->Status=page->Status;
        return out->Generation==page->Generation;
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
