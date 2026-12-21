#define BT_CP_CID 8u
#define BT_CP_DMA_REQUEST 0x20001003u
#define BT_CP_DMA_RESPONSE 0x21002003u

static VOID BtCpOpen(PSIA_LINK link)
{
    const struct { ULONG cmd, size; CHAR name[12]; } open =
        {GLINK_CMD_OPEN | BT_CP_CID << 16,sizeof("bt_cp_ctrl"),"bt_cp_ctrl"};
    if (!link->BtCp.Opening && link->VersionReady)
        link->BtCp.Opening = SiaGlinkSend(link,(const UCHAR *)&open,8 + open.size);
}

static BOOLEAN BtCpHandle(PSIA_LINK link, USHORT cmd, USHORT channel, ULONG arg, ULONG tail, const ULONG *frame)
{
    SIA_BT_CP *cp = &link->BtCp;
    if (cmd == GLINK_CMD_OPEN) {
        CHAR name[sizeof("bt_cp_ctrl")];
        if ((arg & 0xffff) != sizeof(name)) return FALSE;
        SiaFifoRead(link,tail+8,(UCHAR*)name,sizeof(name));
        if (!RtlEqualMemory(name,"bt_cp_ctrl",sizeof(name))) return FALSE;
        cp->Remote = channel;
        SiaGlinkCmd(link,GLINK_CMD_OPEN_ACK,channel,0);
        BtCpOpen(link);
        SiaGlinkIntent(link,BT_CP_CID,1,512);
        return TRUE;
    }
    if (cmd == GLINK_CMD_OPEN_ACK && channel == BT_CP_CID) { cp->Acked = TRUE; return TRUE; }
    if (cmd == GLINK_CMD_CLOSE_ACK && channel == BT_CP_CID) { cp->Opening = cp->Acked = FALSE; return TRUE; }
    if (!cp->Remote || cp->Remote != channel) return FALSE;
    if (cmd == GLINK_CMD_CLOSE) {
        SiaGlinkCmd(link,GLINK_CMD_CLOSE_ACK,channel,0);
        RtlZeroMemory(cp,sizeof(*cp));
    } else if (cmd == GLINK_CMD_INTENT) {
        for (ULONG i = 0; !cp->Available && i < arg; i++) {
            ULONG intent[2];
            SiaFifoRead(link,tail+8+i*8,(UCHAR*)intent,sizeof(intent));
            if (intent[0] >= 19) {
                cp->Available = TRUE;
                cp->Intent = intent[1];
            }
        }
    } else if (cmd == GLINK_CMD_RX_DONE_REUSE && arg == cp->Intent && !cp->Available) {
        cp->Available = TRUE;
    } else if (cmd == GLINK_CMD_RX_INTENT_REQ) {
        ULONG iid = ++cp->NextIntent + 1;
        SiaGlinkCmd(link,GLINK_CMD_INTENT_REQ_ACK,BT_CP_CID,arg <= 512);
        if (arg <= 512) SiaGlinkIntent(link,BT_CP_CID,iid,512);
    } else if (cmd == GLINK_CMD_TX_DATA && frame[0] == 10 && !frame[1]) {
        UCHAR data[10];
        SiaFifoRead(link,tail+16,data,sizeof(data));
        if (*(ULONG UNALIGNED*)data == BT_CP_DMA_RESPONSE && *(ULONG UNALIGNED*)(data+4) == 2 && data[8] == cp->Stream)
            cp->Result = data[9] ? STATUS_DEVICE_CONFIGURATION_ERROR : STATUS_SUCCESS;
    } else return FALSE;
    return TRUE;
}

NTSTATUS SiaBtConfigureDma(PSIA_DEVICE dev, UCHAR stream)
{
    PSIA_LINK link = dev->Link;
    SIA_BT_CP *cp = &link->BtCp;
    BtCpOpen(link);
    ULONGLONG end = KeQueryInterruptTime() + 50000000;
    BOOLEAN requested = FALSE, sent = FALSE;
    cp->Stream = stream;
    cp->Result = STATUS_PENDING;
    while (!dev->Stopping && KeQueryInterruptTime() < end) {
        SiaLinkPoll(dev);
        if (cp->Acked && cp->Remote && !sent) {
            if (cp->Available) {
                UCHAR msg[35] = {0};
                ULONG header[] = {GLINK_CMD_TX_DATA | BT_CP_CID << 16,cp->Intent,19,0,BT_CP_DMA_REQUEST,11};
                RtlCopyMemory(msg,header,sizeof(header));
                msg[24] = stream;
                *(ULONG UNALIGNED*)(msg+25) = 8000;
                const UCHAR config[] = {16,1,14,5,1,1};
                RtlCopyMemory(msg+29,config,sizeof(config));
                if (SiaGlinkSend(link,msg,sizeof(msg))) {
                    cp->Available = FALSE;
                    sent = TRUE;
                }
            } else if (!requested) requested = SiaGlinkCmd(link,GLINK_CMD_RX_INTENT_REQ,BT_CP_CID,19);
        }
        if (sent && cp->Result != STATUS_PENDING) return cp->Result;
        SiaSleep(1);
    }
    return STATUS_IO_TIMEOUT;
}
