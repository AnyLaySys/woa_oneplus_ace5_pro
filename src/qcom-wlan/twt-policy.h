/* SPDX-License-Identifier: BSD-3-Clause-Clear */
#pragma once

static __inline BOOLEAN WcnTwtTrafficBusy(ULONG Count,ULONG *Seen,LONGLONG Now,LONGLONG *Window,LONGLONG *Busy)
{
    if(!*Window){*Seen=Count;*Window=*Busy=Now;}
    if((ULONG)(Count-*Seen)>=32){*Seen=Count;*Window=*Busy=Now;}
    else if(Now-*Window>=1000){*Seen=Count;*Window=Now;}
    return Now-*Busy<3000;
}
