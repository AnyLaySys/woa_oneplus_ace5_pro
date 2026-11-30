#pragma once

static BOOLEAN CamDmaIdentity(CAM *c,ULONG control,ULONG cbar,ULONG sctlr) {
    return control==c->IdentityBank&&((cbar>>16)&3)==1&&(sctlr&1);
}
