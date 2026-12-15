#pragma once

typedef struct {
    const GPU_AOD_SCENE *Scene;
    const GPU_AOD_ROW *Rows;
    const GPU_AOD_GROUP *Groups;
    const GPU_AOD_LAYER *Layers;
    const GPU_AOD_SPRITE *Sprites;
} AOD_SCENE_VIEW;

static AOD_SCENE_VIEW AodSceneView(const VOID *data) {
    const GPU_AOD_SCENE *scene=(const VOID *)((const GPU_AOD_FONT *)data+1);
    const GPU_AOD_ROW *rows=(const VOID *)(scene+1);
    const GPU_AOD_GROUP *groups=(const VOID *)(rows+scene->Rows);
    const GPU_AOD_LAYER *layers=(const VOID *)(groups+scene->Groups);
    return (AOD_SCENE_VIEW){scene,rows,groups,layers,(const VOID *)(layers+scene->Layers)};
}

static const ULONG AodValueMax[]={0,23,59,12,31,6,100};

static BOOLEAN AodSceneValid(const VOID *data,ULONG bytes) {
    if(bytes<sizeof(GPU_AOD_FONT)+sizeof(GPU_AOD_SCENE) || bytes>GPU_AOD_SCENE_MAX_BYTES)return FALSE;
    const GPU_AOD_SCENE *scene=(const VOID *)((const GPU_AOD_FONT *)data+1);
    if(!scene->Rows || scene->Rows>GPU_AOD_SCENE_MAX_ROWS ||
       !scene->Groups || scene->Groups>GPU_AOD_SCENE_MAX_GROUPS ||
       !scene->Layers || scene->Layers>GPU_AOD_SCENE_MAX_LAYERS ||
       !scene->Sprites || scene->Sprites>GPU_AOD_SCENE_MAX_SPRITES ||
       scene->AnchorX>GPU_AOD_SCENE_UNIT)return FALSE;
    for(ULONG i=0;i<3;i++)if(scene->AnchorY[i]>GPU_AOD_SCENE_UNIT)return FALSE;
    ULONG offset=sizeof(GPU_AOD_FONT)+sizeof(*scene)+scene->Rows*sizeof(GPU_AOD_ROW)+
        scene->Groups*sizeof(GPU_AOD_GROUP)+scene->Layers*sizeof(GPU_AOD_LAYER)+scene->Sprites*sizeof(GPU_AOD_SPRITE);
    if(offset>bytes)return FALSE;
    AOD_SCENE_VIEW view=AodSceneView(data);
    for(ULONG i=0;i<scene->Rows;i++) {
        const GPU_AOD_ROW *row=&view.Rows[i];
        if(row->First>=scene->Groups || !row->Count || row->Count>scene->Groups-row->First ||
           !row->Height || row->Height>512 || row->Before>512 || row->Gap>512 || row->EqualWidth>1)return FALSE;
    }
    for(ULONG i=0;i<scene->Groups;i++) {
        const GPU_AOD_GROUP *group=&view.Groups[i];
        if(group->First>=scene->Layers || !group->Count || group->Count>scene->Layers-group->First ||
           group->Width>2048 || (group->Visibility&~0x7f7fu))return FALSE;
    }
    for(ULONG i=0;i<scene->Layers;i++) {
        const GPU_AOD_LAYER *layer=&view.Layers[i];
        ULONG format=layer->Mode&3u;
        if(layer->Value>=RTL_NUMBER_OF(AodValueMax) || layer->Sprite>=scene->Sprites ||
           format>GPU_AOD_TWO_DIGITS || (layer->Mode&~15u) || (layer->Visibility&~0x7f7fu) ||
           layer->X>2048 || layer->Gap>512)return FALSE;
        ULONG last=format==GPU_AOD_INDEX?AodValueMax[layer->Value]:9;
        if(last>=scene->Sprites-layer->Sprite)return FALSE;
    }
    for(ULONG i=0;i<scene->Sprites;i++) {
        const GPU_AOD_SPRITE *sprite=&view.Sprites[i];
        ULONG width=sprite->Width,height=sprite->Height;
        if(!width || width>512 || !height || height>512 || sprite->Offset!=offset ||
           width*height>bytes-offset)return FALSE;
        offset+=width*height;
    }
    return offset==bytes;
}

static BOOLEAN AodVisible(ULONG visibility,ULONG flags) {
    return (flags&(visibility&255u))==(visibility&255u) && !(flags&(visibility>>8));
}

static ULONG AodLayerSprites(const GPU_AOD_LAYER *layer,ULONG value,ULONG indices[3]) {
    ULONG format=layer->Mode&3u, count=0;
    if(format==GPU_AOD_INDEX)indices[count++]=layer->Sprite+value;
    else {
        if(value>=100)indices[count++]=layer->Sprite+value/100;
        if(value>=10 || format==GPU_AOD_TWO_DIGITS)indices[count++]=layer->Sprite+value/10%10;
        indices[count++]=layer->Sprite+value%10;
    }
    return count;
}

static ULONG AodLayerWidth(const AOD_SCENE_VIEW *view,const GPU_AOD_LAYER *layer,const ULONG *indices,ULONG count) {
    ULONG width=(count-1)*layer->Gap;
    for(ULONG i=0;i<count;i++)width+=view->Sprites[indices[i]].Width;
    return width;
}

static ULONG AodGroupWidth(const AOD_SCENE_VIEW *view,const GPU_AOD_GROUP *group,ULONG flags,const ULONG *values) {
    if(!AodVisible(group->Visibility,flags))return 0;
    if(group->Width)return group->Width;
    ULONG width=0;
    for(ULONG i=0;i<group->Count;i++) {
        const GPU_AOD_LAYER *layer=&view->Layers[group->First+i];
        if(!AodVisible(layer->Visibility,flags))continue;
        ULONG indices[3],count=AodLayerSprites(layer,values[layer->Value],indices);
        width+=layer->X+AodLayerWidth(view,layer,indices,count);
    }
    return width;
}

static ULONG AodComposite(ULONG background,ULONG color,ULONG opacity) {
    ULONG alpha=opacity+(opacity>>7),inverse=256-alpha;
    ULONG rb=(((color&0xff00ffu)*alpha+(background&0xff00ffu)*inverse)>>8)&0xff00ffu;
    ULONG g=(((color&0xff00u)*alpha+(background&0xff00u)*inverse)>>8)&0xff00u;
    return 0xff000000u|rb|g;
}

static ULONG AodLayerColor(const GPU_AOD_LAYER *layer,const GPU_AOD_LAYER *layers,ULONG count,
                           ULONG oldFlags,ULONG flags,ULONG progress) {
    BOOLEAN before=AodVisible(layer->Visibility,oldFlags),after=AodVisible(layer->Visibility,flags);
    if(progress==255 || before==after)return after?layer->Color:0;
    for(ULONG i=0;i<count;i++) {
        const GPU_AOD_LAYER *peer=&layers[i];
        if(peer->Sprite!=layer->Sprite || peer->Mode!=layer->Mode || peer->Value!=layer->Value ||
           peer->X!=layer->X || peer->Gap!=layer->Gap ||
           AodVisible(peer->Visibility,oldFlags)!=after || AodVisible(peer->Visibility,flags)!=before)continue;
        if(!after)return 0;
        ULONG alpha=((peer->Color>>24)*(255-progress)+(layer->Color>>24)*progress)/255;
        return (AodComposite(peer->Color,layer->Color,progress)&0xffffffu)|(alpha<<24);
    }
    ULONG alpha=(layer->Color>>24)*(after?progress:255-progress)/255;
    return (layer->Color&0xffffffu)|(alpha<<24);
}

typedef struct {
    ULONG Width,Height,Pitch,Scale;
    LONG Left,Top;
    BOOLEAN Landscape;
    PULONG Pixels;
} AOD_CANVAS;

static VOID AodSceneSprite(const AOD_CANVAS *canvas,const UCHAR *data,const GPU_AOD_SPRITE *sprite,
                           LONG x,LONG y,ULONG color,ULONG fill) {
    LONG startX=canvas->Left+x*(LONG)canvas->Scale/1024;
    LONG startY=canvas->Top+y*(LONG)canvas->Scale/1024;
    LONG endX=canvas->Left+(x+(LONG)sprite->Width)*(LONG)canvas->Scale/1024;
    LONG endY=canvas->Top+(y+(LONG)sprite->Height)*(LONG)canvas->Scale/1024;
    LONG fullWidth=endX-startX,fullHeight=endY-startY;
    endX=startX+fullWidth*(LONG)fill/100;
    LONG left=max(0,startX),top=max(0,startY);
    endX=min(endX,(LONG)canvas->Width);endY=min(endY,(LONG)canvas->Height);
    if(left>=endX || top>=endY)return;
    for(LONG row=top;row<endY;row++) {
        const UCHAR *mask=data+sprite->Offset+(row-startY)*sprite->Height/fullHeight*sprite->Width;
        PULONG pixel=canvas->Landscape?canvas->Pixels+left*canvas->Pitch+canvas->Height-row-1:
            canvas->Pixels+row*canvas->Pitch+left;
        for(LONG col=left;col<endX;col++,pixel+=canvas->Landscape?canvas->Pitch:1) {
            ULONG opacity=mask[(col-startX)*sprite->Width/fullWidth]*(color>>24)/255;
            if(opacity)*pixel=AodComposite(*pixel,color,opacity);
        }
    }
}

static VOID AodSceneDraw(A830_ADAPTER *adapter,const VOID *data,ULONG zone,ULONG flags,const ULONG *values,
                         ULONG oldFlags,ULONG progress) {
    AOD_SCENE_VIEW view=AodSceneView(data);
    const GPU_AOD_SCENE *scene=view.Scene;
    ULONG groupWidths[GPU_AOD_SCENE_MAX_GROUPS],rowWidths[GPU_AOD_SCENE_MAX_ROWS]={0};
    ULONG slots[GPU_AOD_SCENE_MAX_ROWS]={0},width=0,height=0;
    for(ULONG i=0;i<scene->Groups;i++)groupWidths[i]=AodGroupWidth(&view,&view.Groups[i],flags,values);
    for(ULONG i=0;i<scene->Rows;i++) {
        const GPU_AOD_ROW *row=&view.Rows[i];
        ULONG count=0,sum=0,widest=0;
        for(ULONG j=0;j<row->Count;j++) {
            ULONG groupWidth=groupWidths[row->First+j];
            if(groupWidth){count++;sum+=groupWidth;widest=max(widest,groupWidth);}
        }
        if(!count)continue;
        if(row->EqualWidth)slots[i]=widest;
        rowWidths[i]=(row->EqualWidth?widest*count:sum)+(count-1)*row->Gap;
        width=max(width,rowWidths[i]);height+=row->Before+row->Height;
    }
    BOOLEAN landscape=adapter->AodSettings.Landscape!=0;
    AOD_CANVAS canvas={
        .Width=landscape?adapter->DisplayInfo.Height:adapter->DisplayInfo.Width,
        .Height=landscape?adapter->DisplayInfo.Width:adapter->DisplayInfo.Height,
        .Pitch=adapter->DisplayInfo.Pitch/sizeof(ULONG),.Landscape=landscape,.Pixels=(PULONG)adapter->AodFrame->Cpu
    };
    RtlFillMemoryUlong(canvas.Pixels,adapter->AodFrame->Size,0xff000000u|scene->Background);
    if(!width || !height)return;
    canvas.Scale=min(1024u,min(canvas.Width*1024/width,canvas.Height*1024/height));
    LONG areaWidth=(LONG)(width*canvas.Scale/1024),areaHeight=(LONG)(height*canvas.Scale/1024);
    canvas.Left=min(max(0,(LONG)(canvas.Width*scene->AnchorX/GPU_AOD_SCENE_UNIT)-areaWidth/2),(LONG)canvas.Width-areaWidth);
    canvas.Top=min(max(0,(LONG)(canvas.Height*scene->AnchorY[zone]/GPU_AOD_SCENE_UNIT)-areaHeight/2),(LONG)canvas.Height-areaHeight);
    LONG y=0;
    for(ULONG i=0;i<scene->Rows;i++) {
        if(!rowWidths[i])continue;
        const GPU_AOD_ROW *row=&view.Rows[i];
        LONG rowLeft=(LONG)(width-rowWidths[i])/2,x=rowLeft;
        y+=(LONG)row->Before;
        for(ULONG j=0;j<row->Count;j++) {
            ULONG index=row->First+j,groupWidth=groupWidths[index];
            if(!groupWidth)continue;
            const GPU_AOD_GROUP *group=&view.Groups[index];
            ULONG slot=slots[i]?slots[i]:groupWidth;
            LONG groupX=x;
            if(slots[i] && x!=rowLeft) {
                BOOLEAN last=x+(LONG)slot==rowLeft+(LONG)rowWidths[i];
                groupX+=(LONG)(slot-groupWidth)/(last?1:2);
            }
            LONG cursor=groupX;
            for(ULONG k=0;k<group->Count;k++) {
                const GPU_AOD_LAYER *layer=&view.Layers[group->First+k];
                ULONG color=group->Width?AodLayerColor(layer,view.Layers+group->First,group->Count,oldFlags,flags,progress):
                    (AodVisible(layer->Visibility,flags)?layer->Color:0);
                if(!(color>>24))continue;
                ULONG indices[3],count=AodLayerSprites(layer,values[layer->Value],indices);
                ULONG layerWidth=AodLayerWidth(&view,layer,indices,count);
                LONG left=(group->Width?groupX:cursor)+(LONG)layer->X;
                if(layer->Mode&GPU_AOD_CENTER_SPRITE)left-=(LONG)layerWidth/2;
                ULONG fill=layer->Mode&GPU_AOD_CLIP_LEVEL?values[GPU_AOD_LEVEL]:100;
                for(ULONG n=0;n<count;n++) {
                    const GPU_AOD_SPRITE *sprite=&view.Sprites[indices[n]];
                    AodSceneSprite(&canvas,data,sprite,left,y+((LONG)row->Height-(LONG)sprite->Height)/2,color,fill);
                    left+=(LONG)(sprite->Width+layer->Gap);
                }
                cursor+=(LONG)(layer->X+layerWidth);
            }
            x+=(LONG)(slot+row->Gap);
        }
        y+=(LONG)row->Height;
    }
}
