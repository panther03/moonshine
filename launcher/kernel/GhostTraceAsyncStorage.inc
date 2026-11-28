enum { LINK_SOURCE=1,LINK_EXISTING,LINK_CREATE,LINK_WRITE,LINK_SYNC,LINK_CLOSE,
    LINK_VERIFY_OPEN,LINK_VERIFY,LINK_VERIFY_CLOSE,LINK_RENAME,LINK_CLOSE_FAILED,
    CHILD_CHECK,CHILD_CREATE,CHILD_HEADER, CHILD_RETARGET_CHECK,CHILD_RETARGET_CREATE,CHILD_RETARGET_HEADER };
static int branchAsyncActive(void){return WRITER->prepare.phase==MS_PREP_LINKING;}
static int childOpening(void){return branchAsyncActive() && WRITER->prepare.link.phase >= CHILD_CHECK;}
static int branchAsyncWork(void){return branchAsyncActive() && WRITER->prepare.link.phase < LINK_CLOSE_FAILED;}
static int branchAsyncOwns(unsigned nonce,unsigned run){
    const struct TraceLink*l=&WRITER->prepare.link;
    for(unsigned i=0;i<MS_TRACE_PREVIOUS_COUNT;++i){
        const struct TraceLink *old=&PREVIOUS[i].link;
        if(old->phase&&((old->branch.parent.nonce==nonce&&old->branch.parent.run==run)||
            (old->branch.nonce==nonce&&old->branch.run==run)))return 1;
    }
    return branchAsyncActive()&&((l->branch.parent.nonce==nonce&&l->branch.parent.run==run)||
        (l->branch.nonce==nonce&&l->branch.run==run));
}
static void asyncReply(unsigned sequence,unsigned status,unsigned owner,unsigned primary,unsigned oldRun){
    struct MsTraceBranchResponse*r=&WRITER->branchResponse;
    r->ack=sequence;r->status=status;r->reserved[0]=owner;r->reserved[1]=primary;r->reserved[2]=oldRun;branchPublish();
}
static void branchAsyncFinish(struct TraceLink*l,unsigned status){
    struct TracePrepare*p=&WRITER->prepare;
    if(l==&PREVIOUS->link){
        if(l->open && f_close(&l->file)!=FR_OK)status=MS_TRACE_IO;
        else {l->open=0;l->phase=0;}
        if(status){
            // A failed close may still own its FAT handle until shutdown.
            PREVIOUS->failed=1;
            branchAsyncFinish(&p->link,status);
        }else if(PREVIOUS[1].link.phase){
            PREVIOUS[0]=PREVIOUS[1];
            memset(&PREVIOUS[1],0,sizeof(PREVIOUS[1]));
            if(WRITER->queueWake==1){WRITER->queueWake=2;preparePublish();}
        }
        return;
    }
    unsigned sequence=l->sequence,run=l->branch.run,primary=l->primary,old=l->oldRun;
    if(l->open&&f_close(&l->file)!=FR_OK){l->phase=LINK_CLOSE_FAILED;p->phase=MS_PREP_FAILED;p->active=2;p->error=MS_PREP_IO;status=MS_TRACE_IO;}
    else {l->open=0;p->phase=MS_PREP_CONSUMED;p->active=p->created=0;p->error=0;}
    asyncReply(sequence,status,run,primary,old);preparePublish();
}
// Disk proof precedes any overwrite of a private child, after PPC has its banks back.
static unsigned verifyRetarget(const struct MsTraceBranch*b){
    char path[160];FRESULT result;
    if(!branchPath(path,b))return MS_TRACE_BAD_SOURCE;
    for(unsigned i=0;i<2;++i){
        result=f_stat_char(path,NULL);
        if(result==FR_OK)return MS_TRACE_BAD_SOURCE;
        if(result!=FR_NO_FILE&&result!=FR_NO_PATH)return MS_TRACE_IO;
        strcpy(path+strlen(path)-4,branchTemporary);
    }
    return prefixSource(b)?0:MS_TRACE_BAD_SOURCE;
}
// Only the foreground writer advances this operation, between disc requests.
static void openChildStep(void) {
    struct TraceWriter *w = WRITER;
    struct TraceLink *l = &w->prepare.link;
    unsigned char header[64];
    FRESULT result;unsigned error=MS_TRACE_IO;
    const int retarget=l->phase>=CHILD_RETARGET_CHECK;
    const unsigned phase=retarget?l->phase-(CHILD_RETARGET_CHECK-CHILD_CHECK):l->phase;
    if (phase == CHILD_CHECK) {
        char *suffix = w->path + strlen(w->path) - 4;
        memcpy(suffix, completedSuffix, 4);
        result = f_open_char(&l->file, w->path, FA_READ | FA_OPEN_EXISTING);
        memcpy(suffix, "part", 4);
        if (result == FR_NO_FILE || result == FR_NO_PATH) { ++l->phase; return; }
        if (result == FR_OK) l->open = 1;
    } else if (phase == CHILD_CREATE) {
        result = f_open_char(&w->file, w->path, FA_READ | FA_WRITE | FA_CREATE_NEW);
        if (result == FR_OK) { w->active = w->owned = 1; ++l->phase; return; }
    } else {
        if(retarget){
            const unsigned proof=verifyRetarget(&l->branch);
            if(proof){error=proof;goto failed;}
        }
        w->response.bytes=0;
        w->headerHash = traceHeader(header, w->request.nonce, w->request.run, w->request.scene,
                                    w->request.capabilities, w->parent);
        if (f_lseek(&w->file, 0) == FR_OK && writeBytes(header, sizeof(header))) {
            if(retarget && f_size(&w->file)>64)w->rewindSlack=f_size(&w->file);
            w->retained = 0;
            l->phase = LINK_SOURCE;
            publish();
            return;
        }
    }
failed:
    if (!w->failed) fail(error);
    branchAsyncFinish(l,error);
}

static void branchAsyncService(struct TraceLink*l){
    struct TraceWriter*w=WRITER;struct TracePrepare*p=&w->prepare;
    unsigned char raw[128],check[128];char path[160],target[160];UINT done=0;int result=FR_OK;
    if(!l->phase||l->phase>=LINK_CLOSE_FAILED)return;
    MsTraceBranchEncode(raw,&l->branch,MS_TRACE_BRANCH_FORK);
    if(l->phase==LINK_SOURCE){
        if(l!=&PREVIOUS->link&&retireOwns(l->branch.parent.nonce,l->branch.parent.run)){
            if(!retireWork())branchAsyncFinish(l,MS_TRACE_IO);return;
        }
        if(!branchSource(&l->branch,MS_TRACE_BRANCH_FORK)){branchAsyncFinish(l,MS_TRACE_BAD_SOURCE);return;}
        l->phase=LINK_EXISTING;
    }else if(l->phase==LINK_EXISTING){
        if(!branchPath(path,&l->branch)){branchAsyncFinish(l,MS_TRACE_PROTOCOL);return;}
        result=f_open_char(&l->file,path,FA_READ|FA_OPEN_EXISTING);
        if(result==FR_OK){
            l->open=1;
            if(f_size(&l->file)!=128||f_read(&l->file,check,128,&done)!=FR_OK||done!=128||memcmp(raw,check,128))branchAsyncFinish(l,MS_TRACE_BAD_SOURCE);
            else branchAsyncFinish(l,0);
            return;
        }
        if(result!=FR_NO_FILE&&result!=FR_NO_PATH){branchAsyncFinish(l,MS_TRACE_IO);return;}
        l->phase=LINK_CREATE;return;
    }else if(l->phase==LINK_CREATE){
        if(!branchPath(path,&l->branch)){branchAsyncFinish(l,MS_TRACE_PROTOCOL);return;}
        strcpy(path+strlen(path)-4,branchTemporary);l->generation=w->referenceGeneration++;
        result=f_open_char(&l->file,path,FA_WRITE|FA_CREATE_NEW);
        if(result==FR_OK){l->open=1;l->phase=LINK_WRITE;}
    }else if(l->phase==LINK_WRITE){
        result=f_write(&l->file,raw,128,&done);if(result==FR_OK&&done!=128)result=FR_DISK_ERR;
        if(result==FR_OK)l->phase=LINK_SYNC;
    }else if(l->phase==LINK_SYNC){result=f_sync(&l->file);if(result==FR_OK)l->phase=LINK_CLOSE;
    }else if(l->phase==LINK_CLOSE||l->phase==LINK_VERIFY_CLOSE){
        result=f_close(&l->file);
        if(result==FR_OK){l->open=0;l->phase=l->phase==LINK_CLOSE?LINK_VERIFY_OPEN:LINK_RENAME;}
        else {if(l==&PREVIOUS->link){l->phase=LINK_CLOSE_FAILED;PREVIOUS->failed=1;branchAsyncFinish(&p->link,MS_TRACE_IO);return;}
            l->phase=LINK_CLOSE_FAILED;p->phase=MS_PREP_FAILED;p->active=2;p->error=MS_PREP_IO;asyncReply(l->sequence,MS_TRACE_IO,l->branch.run,l->primary,l->oldRun);preparePublish();return;}
    }else if(l->phase==LINK_VERIFY_OPEN){
        branchPath(path,&l->branch);strcpy(path+strlen(path)-4,branchTemporary);
        result=f_open_char(&l->file,path,FA_READ|FA_OPEN_EXISTING);if(result==FR_OK){l->open=1;l->phase=LINK_VERIFY;}
    }else if(l->phase==LINK_VERIFY){
        if(f_size(&l->file)!=128||f_read(&l->file,check,128,&done)!=FR_OK||done!=128||memcmp(raw,check,128)){branchAsyncFinish(l,MS_TRACE_BAD_SOURCE);return;}
        l->phase=LINK_VERIFY_CLOSE;
    }else if(l->phase==LINK_RENAME){
        branchPath(target,&l->branch);strcpy(path,target);strcpy(path+strlen(path)-4,branchTemporary);
        result=f_rename_char(path,target);
        if(result==FR_OK){
            if(w->referenceGeneration==l->generation+1u&&referenceCacheCurrent(l->generation)){
                referenceCacheAdd(l->branch.parent.nonce,l->branch.parent.run);referenceCacheSeal();
            }
            branchAsyncFinish(l,0);return;
        }
    }
    if(result!=FR_OK)branchAsyncFinish(l,MS_TRACE_IO);
}
// Only the branch worker can publish this child's map.
static unsigned retargetChild(const struct MsTraceRequest*q){
    struct TraceWriter*w=WRITER;struct TraceLink*l=&w->prepare.link;
    struct MsTraceBranchRequest bind;struct MsTraceBranch b;
    if(!branchAsyncActive()||(!childOpening()&&l->phase!=LINK_SOURCE&&l->phase!=LINK_EXISTING)||l->open)return MS_TRACE_BUSY;
    sync_before_read((void*)&BRANCHBOX->payload,128);
    memcpy(&bind,(const void*)&BRANCHBOX->request,sizeof(bind));
    memcpy(&b,(const void*)&BRANCHBOX->payload,sizeof(b));
    if(bind.magic!=MS_TRACE_BRANCH_MAGIC||bind.version!=MS_TRACE_BRANCH_VERSION||bind.bootNonce!=q->nonce||
       bind.sequence!=l->sequence||bind.operation!=MS_TRACE_BRANCH_RETARGET||bind.kind!=q->sequence||
       bind.run!=q->run||bind.nonce!=l->branch.parent.chunk||w->parent[2]!=bind.nonce||
       memcmp(&b,&l->branch,16)||memcmp(&b.ownerKind,&l->branch.ownerKind,16)||
       b.parent.nonce!=w->parent[0]||b.parent.run!=w->parent[1]||b.parent.chunk==bind.nonce||
       b.fence.headerHash!=l->branch.fence.headerHash||!MsTraceBranchValid(&b,MS_TRACE_BRANCH_FORK))return MS_TRACE_BAD_SOURCE;
    if(retireOwns(b.parent.nonce,b.parent.run)&&(!retireRetaining(&w->retiring)||!retireWork()||
       b.fence.fileBytes>w->retiring.bytes||b.parent.chunk>w->retiring.headerHash))return MS_TRACE_BAD_SOURCE;
    if(!childOpening())l->phase=CHILD_RETARGET_HEADER;
    else if(l->phase<CHILD_RETARGET_CHECK)l->phase+=CHILD_RETARGET_CHECK-CHILD_CHECK;
    w->parent[2]=b.parent.chunk;w->request.scene=q->scene;l->branch=b;
    w->retained=1; // Preserve the old file if the deferred proof finds a collision.
    return 0;
}
static void continueRefuse(const struct MsTraceRequest*q,const struct MsTraceBranchRequest*b,unsigned status){
    struct TraceWriter*w=WRITER;
    if(b&&b->sequence&&!branchAsyncActive())asyncReply(b->sequence,status,0,q->sequence,b->run);
    w->response.ackRequest=q->sequence;w->response.error=status;publish();
}
static int continueStart(const struct MsTraceRequest*q){
    struct TraceWriter*w=WRITER;struct TracePrepare*p=&w->prepare;
    struct MsTraceBranchRequest request;struct MsTraceBranch branch;struct MsTraceRequest old;
    struct RetainPlan retained;FIL next;char path[160];unsigned preserve=0,oldRun,phase;int cold,nested;
    sync_before_read((void*)&BRANCHBOX->request,32);memcpy(&request,(const void*)&BRANCHBOX->request,32);
    struct TracePrevious*park=&PREVIOUS[PREVIOUS[0].link.phase!=0];
    nested=request.operation==MS_TRACE_BRANCH_QUEUE;
    if(w->queueWake){w->queueWake=0;preparePublish();}
    if(w->branchDeleting || (nested ? (!branchAsyncActive()||PREVIOUS->failed||
       !w->active||w->retained||p->link.phase>=LINK_CLOSE_FAILED||p->link.sequence!=request.sequence||
       p->link.branch.run!=w->request.run||w->branchResponse.status!=MS_TRACE_BRANCH_PENDING)
       : branchAsyncActive())){continueRefuse(q,0,MS_TRACE_BUSY);return 0;}
    if(request.magic!=MS_TRACE_BRANCH_MAGIC||request.version!=MS_TRACE_BRANCH_VERSION||request.bootNonce!=q->nonce||
       !request.sequence||(!nested&&(request.sequence==w->branchResponse.ack||request.operation!=MS_TRACE_BRANCH_ASYNC_CONTINUE))||
       request.kind!=q->sequence||request.nonce>1||request.run!=w->request.run){continueRefuse(q,&request,MS_TRACE_PROTOCOL);return 0;}
    if(nested && park->link.phase){
        w->queueWake=1;continueRefuse(q,0,MS_TRACE_BUSY);return 0;
    }
    sync_before_read((void*)&BRANCHBOX->payload,96);memcpy(&branch,(const void*)&BRANCHBOX->payload,96);
    if(!MsTraceBranchValid(&branch,MS_TRACE_BRANCH_FORK)||branch.nonce!=q->nonce||branch.run!=q->run||branch.game!=GAME_ID||
       branch.capabilities!=q->capabilities||branch.ownerKind!=MS_TRACE_BRANCH_FORK_OWNER||branch.ownerId!=1||branch.ownerGeneration!=1||
       q->run==request.run){continueRefuse(q,&request,MS_TRACE_BAD_SOURCE);return 0;}
    if(prepareDoorbell())prepareReceive();
    phase = p->phase;
    cold = nested || (phase >= MS_PREP_MKDIR && phase <= MS_PREP_CREATE && !p->active && !p->created);
    // A closed parent may already be finishing after a reset. The new writer
    // needs a retirement slot only when it still owns a live file to hand off.
    if(w->recovery.phase||p->error||
       (!nested && w->retiring.phase && (w->active || !retireWork() || retireOwns(q->nonce,q->run) ||
        (retireOwns(branch.parent.nonce,branch.parent.run) && !retireRetaining(&w->retiring))))||
       (!cold && (phase<MS_PREP_HEADER || phase>MS_PREP_READY || p->active!=1 || !p->created)) ||
       (!nested && (p->request.run!=q->run||p->request.bootNonce!=q->nonce||p->request.capabilities!=q->capabilities))||
       !SusamuneCfgStorageAvailable() || strlen(SusamuneCfgStoragePrefix())>sizeof(path)-70){continueRefuse(q,&request,MS_TRACE_BUSY);return 0;}
    oldRun=w->request.run;old=w->request;old.operation=MS_TRACE_RETIRE;
    if(w->active){
        if(request.nonce){if(!retainInspect(oldRun,&retained)){continueRefuse(q,&request,MS_TRACE_BUSY);return 0;}preserve=1;}
        else if((branch.parent.nonce==q->nonce&&branch.parent.run==oldRun)||w->retained){continueRefuse(q,&request,MS_TRACE_BUSY);return 0;}
    }
    if (cold) {
        // A RAM checkpoint has already written its source in this directory.
        // Both existence checks on the new identity still precede its first write.
        _sprintf(path,fileFormat,SusamuneCfgStoragePrefix(),q->nonce,q->run);
    } else if(prepareTakeInto(q,&next,path)!=1){continueRefuse(q,&request,MS_TRACE_BUSY);return 0;}
    if(nested){
        if (w->retiring.phase&&!retireWork()) {continueRefuse(q,&request,MS_TRACE_BUSY);return 0;}
        if (retireOwns(branch.parent.nonce,branch.parent.run) && !retireRetaining(&w->retiring)) {
            continueRefuse(q,&request,MS_TRACE_BUSY);return 0;
        }
        park->link=p->link;park->retiring=w->retiring;
        w->retiring.phase=0;
    }
    if(w->active){
        if(preserve)retainMove(&retained);
        else if(!retireDetachOwned(&old,&request)){
            if(nested){w->retiring=park->retiring;park->link.phase=park->retiring.phase=0;}
            if (!cold) {p->file=next;strcpy(p->path,path);p->active=p->created=1;p->phase=phase;preparePublish();}
            continueRefuse(q,&request,MS_TRACE_BUSY);return 0;
        }
    }
    // From here the child owns the live writer, even if its first header write fails.
    if (!cold) w->file=next;
    strcpy(w->path,path);w->request=*q;w->request.operation=MS_TRACE_START;
    w->response.ackRequest=q->sequence;w->response.phase=MS_TRACE_OPENING;w->response.error=0;w->response.bytes=w->response.ackChunk=0;
    w->offset=w->headerWritten=w->failed=0;w->active=w->owned=!cold;w->retained=1;
    memset(&w->metrics,0,sizeof(w->metrics));memset(&w->chunk,0,sizeof(w->chunk));w->chunk.run=oldRun;
    w->parent[0]=branch.parent.nonce;w->parent[1]=branch.parent.run;w->parent[2]=branch.parent.chunk;
    memset(&p->link,0,sizeof(p->link));p->link.branch=branch;p->link.sequence=request.sequence;p->link.primary=q->sequence;p->link.oldRun=oldRun;p->link.phase=cold?CHILD_CHECK:CHILD_HEADER;
    if(nested)p->request.run=q->run;
    p->phase=MS_PREP_LINKING;p->active=p->created=0;p->error=0;retirePreserve(branch.parent.nonce,branch.parent.run);
    w->response.phase=MS_TRACE_RECORDING;
    asyncReply(request.sequence,MS_TRACE_BRANCH_PENDING,q->run,q->sequence,oldRun);preparePublish();
    // PPC can reuse its two banks now. File creation and map publication
    // must both succeed before the resulting ghost can become saveable.
    publish();
    return 1;
}
