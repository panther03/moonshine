namespace {
volatile MsTraceFenceInfo &fenceMailbox=*reinterpret_cast<volatile MsTraceFenceInfo*>(MS_TRACE_CONTROL_PPC+MS_TRACE_FENCE_INFO_OFFSET);
volatile MsTraceBranchMailbox &branchMailbox=*reinterpret_cast<volatile MsTraceBranchMailbox*>(MS_TRACE_CONTROL_PPC+MS_TRACE_BRANCH_MAILBOX_OFFSET);
GhostCheckpoints::Pin*pendingFence(){
    GhostCheckpoints::Pin*next=nullptr;if(!checkpoints)return next;
    for(unsigned i=0;i<GhostCheckpoints::kPins;++i){auto&p=checkpoints->pins.pins[i];
        if(p.phase==GhostCheckpoints::PENDING&&p.prefix.nonce==s.response.nonce&&p.prefix.run==s.run&&(!next||p.prefix.chunk<next->prefix.chunk))next=&p;
    }return next;
}
unsigned checkpointBoundary(){auto*p=pendingFence();return p?p->prefix.chunk:~0u;}
bool sourcePinned(){return checkpoints&&GhostCheckpoints::sourceOwned(checkpoints->pins,s.response.nonce,s.run);}
bool forkBlocksCapture(){return checkpoints&&checkpoints->phase!=FORK_NONE&&checkpoints->phase!=FORK_PUBLISHING;}
bool atomicContinuationPending(){return checkpoints&&(checkpoints->phase==FORK_FAST_PENDING||checkpoints->phase>=FORK_REWIND_READY);}
void releaseFork(){
    auto&c=*checkpoints;if(c.ownsLoad){
        if(c.pins.loadRequest)GhostCheckpoints::forkAcknowledged(c.pins,c.load,c.newRun);
        GhostCheckpoints::releaseLoad(c.pins,c.load);c.ownsLoad=false;
    }
}
void forkFailed(unsigned error){auto&c=*checkpoints;c.error=error?error:MS_TRACE_BAD_SOURCE;c.phase=FORK_FAILED;releaseFork();}
bool publishFork(){
    auto&c=*checkpoints;auto*p=GhostCheckpoints::find(c.pins,c.snapshot.prefix);if(!p||!GhostCheckpoints::ready(*p))return false;
    DCInvalidateRange((void*)&branchMailbox.response,32);MsTraceBranchResponse response;memcpy(&response,(const void*)&branchMailbox.response,32);
    DCInvalidateRange((void*)&branchMailbox.request,32);const unsigned previous=branchMailbox.request.sequence;
    if(response.magic!=MS_TRACE_BRANCH_MAGIC||response.version!=MS_TRACE_BRANCH_VERSION||response.bootNonce!=s.response.nonce||
       response.ack!=previous||previous==~0u)return false;
    MsTraceBranch map={s.response.nonce,c.newRun,c.snapshot.game,c.snapshot.capabilities,c.snapshot.prefix,p->fence,kForkOwner,1,1,0};
    if(!MsTraceBranchValid(&map,MS_TRACE_BRANCH_FORK)||
       !GhostTraceBranchOwner::claim(&branchMailbox,s.response.nonce,&c))return false;
    MsTraceBranchRequest request={MS_TRACE_BRANCH_MAGIC,MS_TRACE_BRANCH_VERSION,s.response.nonce,0,MS_TRACE_BRANCH_STORE,MS_TRACE_BRANCH_FORK,s.response.nonce,c.newRun};
    memcpy((void*)&branchMailbox.payload,&map,96);memcpy((void*)&branchMailbox.request,&request,32);
    DCStoreRange((void*)&branchMailbox.payload,128);c.branchSequence=previous+1;
    branchMailbox.request.sequence=c.branchSequence;DCStoreRange((void*)&branchMailbox.request,32);return true;
}
void pollFastContinuation(){
    auto&c=*checkpoints;
    DCInvalidateRange((void*)&branchMailbox.response,32);MsTraceBranchResponse r;memcpy(&r,(const void*)&branchMailbox.response,32);
    if(c.phase==FORK_QUEUE_IO){
        if(s.response.ackRequest!=s.request)return;
        auto *pin=GhostCheckpoints::find(c.pins,c.retarget.prefix);
        const bool accepted=r.magic==MS_TRACE_BRANCH_MAGIC&&r.version==MS_TRACE_BRANCH_VERSION&&
            r.bootNonce==s.response.nonce&&r.ack==c.branchSequence&&r.reserved[0]==c.queuedRun&&
            r.reserved[1]==s.request&&r.reserved[2]==s.run;
        if(accepted){
            // ARM now holds both old graph edges. Move the foreground reference
            // only after it releases the old writer's banks.
            releaseFork();
            c.snapshot=c.retarget;c.oldRun=s.run;c.newRun=c.queuedRun;c.atomicRequest=s.request;
            c.ownsLoad=GhostCheckpoints::retainPrefixLoad(c.pins,c.snapshot.prefix,c.load)!=nullptr;
            if(!c.ownsLoad||!GhostCheckpoints::forkIssued(c.pins,c.load,c.newRun))c.canceled=true;
            c.canceled|=c.queueCanceled;
            c.queueBlocked=false;c.phase=FORK_FAST_PENDING;
        }else{
            c.queueBlocked=true;c.refusedSequence=s.request;
            c.phase=c.queueCanceled?FORK_PUBLISHING:FORK_REWIND_REFUSED;
            if(!c.canceled&&!s.spinInstalled){
                s.spinInstalled=GhostSpinObservation::install(s.spin,GhostSpinObservation::RECORD);
                if(!s.spinInstalled)s.error=MS_TRACE_BAD_SOURCE;
            }
            if(c.canceled){s.ending=MS_TRACE_RELEASE;c.phase=FORK_UNTRACKED;}
        }
        if(pin){--pin->references;GhostCheckpoints::collect(*pin);}
    }
    const bool reply=r.magic==MS_TRACE_BRANCH_MAGIC&&r.version==MS_TRACE_BRANCH_VERSION&&r.bootNonce==s.response.nonce&&
        r.ack==c.branchSequence&&r.reserved[1]==c.atomicRequest&&r.reserved[2]==c.oldRun;
    if((c.phase==FORK_REWIND_IO||c.phase==FORK_RETARGET_IO)&&s.response.ackRequest==s.request){
        if(s.response.phase==MS_TRACE_FAILED||s.response.error!=0){
            if(s.response.error==MS_TRACE_BUSY&&s.response.phase==MS_TRACE_RECORDING)c.phase=FORK_REWIND_REFUSED;
            else {c.error=s.response.error?s.response.error:MS_TRACE_PROTOCOL;c.phase=FORK_FAILED;}
        }else {
            if(c.phase==FORK_RETARGET_IO)c.snapshot=c.retarget;
            c.phase=FORK_REWIND_ACKED;
        }
    }
    if(c.phase==FORK_FAST_PENDING){
        if(s.response.ackRequest!=c.atomicRequest||!reply)return;
        if(r.reserved[0]==c.newRun){
            const MsTraceResponse accepted=s.response;
            if(!initializeCapture(c.newRun,c.snapshot.scene,false)){
                // ARM ended the old leases even when the local hook refuses reset.
                memset(s.used,0,sizeof(s.used));memset(s.sealed,0,sizeof(s.sealed));memset(s.sent,0,sizeof(s.sent));
                s.run=c.newRun;c.canceled=true;c.error=MS_TRACE_BAD_SOURCE;
            }
            s.response=accepted;s.command=MS_TRACE_START;s.ordinary=true;
            s.parentNonce=c.snapshot.prefix.nonce;s.parentRun=c.snapshot.prefix.run;s.parentChunk=c.snapshot.prefix.chunk;
            s.runFlags=MS_TRACE_CONTINUATION_RUN_FLAGS;
            if(accepted.error||accepted.phase!=MS_TRACE_RECORDING){c.canceled=true;c.error=accepted.error?accepted.error:MS_TRACE_BAD_SOURCE;}
        }else if(!r.reserved[0]){
            // ARM refused ownership, so the old writer and its banks are still live.
            GhostTraceBranchOwner::release(&branchMailbox,s.response.nonce,&c);
            if(!c.canceled&&r.status==MS_TRACE_BUSY&&s.response.phase!=MS_TRACE_FAILED){
                GhostCheckpoints::forkAcknowledged(c.pins,c.load,c.newRun);
                c.fast=false;c.phase=FORK_FENCE;s.response.error=0;
                return;
            }
            c.error=r.status?r.status:MS_TRACE_BAD_SOURCE;
            releaseFork();c.fast=false;c.phase=c.canceled?FORK_NONE:FORK_FAILED;
            return;
        }else return;
        c.phase=c.canceled?FORK_UNTRACKED:FORK_FAST_READY;
        if(c.canceled)s.ending=MS_TRACE_RELEASE;
    }
    if(!reply||r.status==MS_TRACE_BRANCH_PENDING)return;
    if(r.status){c.error=r.status;c.canceled=true;s.ending=MS_TRACE_RELEASE;c.phase=FORK_UNTRACKED;}
    else c.durable=true;
    GhostTraceBranchOwner::release(&branchMailbox,s.response.nonce,&c);releaseFork();
    if(c.phase==FORK_PUBLISHING){c.phase=FORK_NONE;c.fast=false;c.snapshot={};}
    else if(c.phase==FORK_UNTRACKED&&s.request==s.response.ackRequest&&
        (s.response.phase==MS_TRACE_DISCARDED||s.response.phase==MS_TRACE_SAVED||s.response.phase==MS_TRACE_FAILED)){
        c.phase=FORK_NONE;c.fast=false;c.snapshot={};
    }
}
void checkpointPoll(){
    if(!checkpoints)return;auto&c=*checkpoints;
    for(unsigned i=0;i<GhostCheckpoints::kPins;++i){auto&p=c.pins.pins[i];if(p.phase!=GhostCheckpoints::PENDING||p.prefix.nonce!=s.response.nonce||p.prefix.run!=s.run)continue;
        if(s.response.phase==MS_TRACE_FAILED){MsTraceFenceInfo empty={};GhostCheckpoints::acknowledge(c.pins,p.prefix.nonce,p.prefix.run,p.request,empty,s.response.error?s.response.error:MS_TRACE_IO);continue;}
        if(!p.request||s.response.ackRequest!=p.request)continue;
        DCInvalidateRange((void*)&fenceMailbox,32);MsTraceFenceInfo info;memcpy(&info,(const void*)&fenceMailbox,32);
        if(!GhostCheckpoints::acknowledge(c.pins,p.prefix.nonce,p.prefix.run,p.request,info,0)){
            MsTraceFenceInfo empty={};GhostCheckpoints::acknowledge(c.pins,p.prefix.nonce,p.prefix.run,p.request,empty,MS_TRACE_PROTOCOL);
        }
    }
    if(c.fast){pollFastContinuation();return;}
    if(c.phase==FORK_NONE||c.phase==FORK_READY||c.phase==FORK_FAILED)return;
    if(c.phase==FORK_FENCE){
        auto*p=GhostCheckpoints::find(c.pins,c.snapshot.prefix);
        if(!p||p->phase==GhostCheckpoints::FAILED){forkFailed(MS_TRACE_BAD_SOURCE);return;}
        if(!GhostCheckpoints::ready(*p))return;
        if(!GhostCheckpoints::forkIssued(c.pins,c.load,c.newRun)){forkFailed(MS_TRACE_PROTOCOL);return;}
        c.phase=FORK_SOURCE;if(s.command==MS_TRACE_START){flushRandom();s.ending=sourcePinned()?MS_TRACE_KEEP:discardOperation();}
    }
    if(c.phase==FORK_SOURCE){
        if(s.response.phase==MS_TRACE_FAILED){forkFailed(s.response.error);return;}
        if(s.request!=s.response.ackRequest||
           (s.response.phase!=MS_TRACE_SAVED&&s.response.phase!=MS_TRACE_IDLE&&s.response.phase!=MS_TRACE_DISCARDED))return;
        if(c.canceled){releaseFork();c.phase=FORK_NONE;return;}
        if(!startCapture(c.newRun,c.snapshot.scene,false)){forkFailed(MS_TRACE_PROTOCOL);return;}
        s.ordinary=true;c.phase=FORK_TAIL;return;
    }
    if(c.phase==FORK_TAIL){
        if(s.response.phase==MS_TRACE_FAILED){forkFailed(s.response.error);return;}
        if(s.request!=s.response.ackRequest||s.response.phase!=MS_TRACE_RECORDING)return;
        if(c.canceled){s.ending=MS_TRACE_DISCARD;c.phase=FORK_DISCARD;return;}
#if IS_EMULATOR && !MOONSHINE_GHOST_TRACE_CONTROL
        const auto *pin = GhostCheckpoints::find(c.pins, c.snapshot.prefix);
        if (!pin) { forkFailed(MS_TRACE_BAD_SOURCE); return; }
        MsTraceBranch branch = {s.response.nonce, c.newRun, c.snapshot.game, c.snapshot.capabilities,
            c.snapshot.prefix, pin->fence, kForkOwner, 1, 1, 0};
        const int copied=DolphinTrace::forkImage(branch);
        if(!copied)return;
        if(copied<0) {
            c.error = MS_TRACE_BAD_SOURCE;
            s.ending = MS_TRACE_DISCARD;
            c.phase = FORK_DISCARD;
            return;
        }
        c.phase = FORK_READY;
#else
        if(publishFork())c.phase=FORK_MAP;
#endif
        return;
    }
    if(c.phase==FORK_MAP){
        DCInvalidateRange((void*)&branchMailbox.response,32);MsTraceBranchResponse response;memcpy(&response,(const void*)&branchMailbox.response,32);
        if(response.magic!=MS_TRACE_BRANCH_MAGIC||response.version!=MS_TRACE_BRANCH_VERSION||response.bootNonce!=s.response.nonce){forkFailed(MS_TRACE_PROTOCOL);return;}
        if(response.ack!=c.branchSequence)return;
        GhostTraceBranchOwner::release(&branchMailbox,s.response.nonce,&c);
        if(response.status){c.error=response.status;s.ending=MS_TRACE_DISCARD;c.phase=FORK_DISCARD;return;}
        if(c.canceled){s.ending=MS_TRACE_KEEP;c.phase=FORK_DISCARD;return;}
        c.phase=FORK_READY;return;
    }
    if(c.phase==FORK_DISCARD&&s.request==s.response.ackRequest&&
       (s.response.phase==MS_TRACE_DISCARDED||s.response.phase==MS_TRACE_SAVED||s.response.phase==MS_TRACE_FAILED)){
        releaseFork();c.phase=c.canceled?FORK_NONE:FORK_FAILED;
    }
}
bool issueCheckpointFence(){
    auto*p=pendingFence();if(!p)return false;
    if(!p->request&&s.request==s.response.ackRequest&&s.command==MS_TRACE_START){
        command(MS_TRACE_FENCE,p->prefix.chunk);p->request=s.request;
    }return true;
}
}
bool installCheckpoints(CheckpointController&c){
    unsigned nonce;if(checkpoints||!backendIdentity(nonce))return false;c={};GhostCheckpoints::init(c.pins);c.serial=1;checkpoints=&c;return true;
}
CheckpointCapture captureCheckpoint(CheckpointSnapshot &out) {
    out = {};
    if(bufferingRam())return CheckpointCapture::BankBusy;
    if (!checkpoints || !s.ordinary) return CheckpointCapture::Unavailable;
    if (recording()) service();
    if (checkpoints->pins.candidate != GhostCheckpoints::kNone)
        return CheckpointCapture::Unavailable;
    if (s.error) return CheckpointCapture::WriterFailed;
    if (!recording()) return CheckpointCapture::Unavailable;
    drainSpin();
    flushRandom();
    if (s.ending || !s.frame) return CheckpointCapture::Unavailable;

    auto &controller = *checkpoints;
    MsTracePrefix prefix;
    if (!s.used[s.active] && controller.lastPrefix.nonce == s.response.nonce &&
        controller.lastPrefix.run == s.run && controller.lastRecords == s.records) {
        prefix = controller.lastPrefix;
    } else {
        const unsigned index = s.active;
        if (!controller.serial) return CheckpointCapture::Unavailable;
        // Sealing another bank before the ACK would leave nowhere to record.
        if (s.sealed[index] || s.sealed[index ^ 1u]) return CheckpointCapture::BankBusy;
        if (!s.used[index]) return CheckpointCapture::Unavailable;
        prefix = {s.response.nonce, s.run, controller.serial++, s.frame, s.tick, s.next,
                  s.used[index], s.hash[index]};
        // Ownership must exist before this chunk can be published to ARM.
        if (!GhostCheckpoints::capture(controller.pins, prefix, 0)) return CheckpointCapture::Unavailable;
        seal();
        controller.lastPrefix = prefix;
        controller.lastRecords = s.records;
    }
    if (controller.pins.candidate == GhostCheckpoints::kNone &&
        !GhostCheckpoints::capture(controller.pins, prefix, 0)) return CheckpointCapture::Unavailable;
    out.magic = kCheckpointMagic;
    out.version = kCheckpointVersion;
    out.prefix = prefix;
    out.game = s.game;
    out.scene = s.scene;
    out.capabilities = s.capabilities;
    service();
    if(controller.pins.candidate>=GhostCheckpoints::kPins||controller.pins.pins[controller.pins.candidate].phase==GhostCheckpoints::FAILED){
        GhostCheckpoints::abandon(controller.pins);
        out={};
        return CheckpointCapture::WriterFailed;
    }
    return CheckpointCapture::Captured;
}
void abandonCheckpoint(){if(checkpoints)GhostCheckpoints::abandon(checkpoints->pins);}
bool checkpointSaved(unsigned slot,unsigned generation,bool captured){
    if(!checkpoints)return true;auto&state=checkpoints->pins;
    // A RAM-only save may coexist with an archive import's candidate.
    if(captured&&state.candidate<GhostCheckpoints::kPins)return GhostCheckpoints::commit(state,slot,generation);
    if(slot>=GhostCheckpoints::kSlots)return false;auto old=state.slots[slot];
    if(old.pin<GhostCheckpoints::kPins)GhostCheckpoints::clear(state,slot,old.generation);return true;
}
void checkpointCleared(unsigned slot,unsigned generation){if(checkpoints)GhostCheckpoints::clear(checkpoints->pins,slot,generation);}
int checkpointReady(const CheckpointSnapshot&v){
    if(!checkpointValid(v))return -1;if(!v.magic)return 1;if(!checkpoints)return -1;
    auto*p=GhostCheckpoints::find(checkpoints->pins,v.prefix);if(!p||p->phase==GhostCheckpoints::FAILED)return -1;return GhostCheckpoints::ready(*p)?1:0;
}
bool checkpointSourceOwned(unsigned nonce,unsigned run){return checkpoints&&GhostCheckpoints::sourceOwned(checkpoints->pins,nonce,run);}
bool checkpointExport(CheckpointSnapshot&v){
    if(!checkpointValid(v))return false;if(!v.magic)return true;if(!checkpoints)return false;
    auto*pin=GhostCheckpoints::find(checkpoints->pins,v.prefix);
    if(!pin||!GhostCheckpoints::ready(*pin))return false;
    v.fence=pin->fence;return checkpointValid(v);
}
bool importCheckpoint(const CheckpointSnapshot&v){
    if(!checkpointValid(v))return false;
    if(!v.magic)return !checkpoints||checkpoints->pins.candidate==GhostCheckpoints::kNone;
    return checkpoints&&v.fence.sequence&&GhostCheckpoints::adoptDurable(checkpoints->pins,v.prefix,v.fence);
}
bool checkpointLoadValid(const CheckpointSnapshot&v,unsigned slot,unsigned generation){
    if(!checkpointValid(v))return false;if(!v.magic)return true;
    if(!checkpoints||slot>=GhostCheckpoints::kSlots||!generation)return false;
    const auto&saved=checkpoints->pins.slots[slot];
    if(saved.generation!=generation||saved.pin>=GhostCheckpoints::kPins)return false;
    const auto&p=checkpoints->pins.pins[saved.pin];
    return p.references&&p.phase!=GhostCheckpoints::EMPTY&&MsTracePrefixSame(&p.prefix,&v.prefix);
}
bool takeRewindRefusal(){
    if(!checkpoints||checkpoints->phase!=FORK_REWIND_REFUSED)return false;
    auto&c=*checkpoints;c.phase=c.durable?FORK_NONE:FORK_PUBLISHING;c.fast=!c.durable;
    return true;
}
int beginFastContinuation(const CheckpointSnapshot&v,unsigned slot,unsigned generation,unsigned newRun){
    if(!checkpointLoadValid(v,slot,generation)||!v.magic)return -1;
#if IS_EMULATOR && !MOONSHINE_GHOST_TRACE_CONTROL
    // The in-memory writer joins the saved prefix through the durable path.
    return 0;
#endif
    if (!checkpoints || !bootReady || !GhostMemory::ready()) return 0;
    auto &state=*checkpoints;
    // ARM can finish publishing after the last gameplay poll. Reuse the
    // current branch only while it still owns a private map.
    if (state.phase==FORK_NONE || state.phase==FORK_PUBLISHING) poll();
    if (state.phase==FORK_PUBLISHING) pollFastContinuation();
    if (state.phase==FORK_NONE || state.phase==FORK_PUBLISHING) {
        // The child header already names this prefix. Until the first chunk
        // leaves PPC, rewinding its private tail needs no new file or branch.
        if (!state.error && s.game==v.game && s.capabilities==v.capabilities &&
            s.parentNonce==v.prefix.nonce && s.parentRun==v.prefix.run &&
            (s.parentChunk==v.prefix.chunk || state.phase==FORK_PUBLISHING) &&
            s.scene==v.scene && !sourcePinned() &&
            s.command==MS_TRACE_START && s.response.phase==MS_TRACE_RECORDING &&
            s.response.ackRequest==s.request && !s.response.error && s.request!=~0u &&
            !s.finishPending && !s.publishFinish && !s.ending && !s.error) {
            if (s.parentChunk != v.prefix.chunk) {
                const auto *pin = GhostCheckpoints::find(state.pins, v.prefix);
                if (state.phase != FORK_PUBLISHING || state.durable || !state.ownsLoad ||
                    state.newRun != s.run || !pin || !GhostCheckpoints::ready(*pin) ||
                    v.game != s.game || v.capabilities != s.capabilities ||
                    GhostTraceBranchOwner::state.owner != &state) return 0;
                // The pending map holds its own copy. Its load pin protects this
                // entire parent file while the replacement edge is published.
                const MsTraceBranch map = {s.response.nonce,s.run,v.game,v.capabilities,v.prefix,pin->fence,kForkOwner,1,1,0};
                const MsTraceBranchRequest branch = {MS_TRACE_BRANCH_MAGIC,MS_TRACE_BRANCH_VERSION,s.response.nonce,
                    state.branchSequence,MS_TRACE_BRANCH_RETARGET,s.request+1,s.parentChunk,s.run};
                memcpy((void*)&branchMailbox.payload,&map,sizeof(map));
                memcpy((void*)&branchMailbox.request,&branch,sizeof(branch));
                DCStoreRange((void*)&branchMailbox.payload,128);
                const MsTraceRequest request = {MS_TRACE_MAGIC,MS_TRACE_VERSION,s.response.nonce,++s.request,
                    MS_TRACE_RETARGET,s.run,v.scene,s.capabilities};
                state.retarget=v;state.restoreActions=0;state.phase=FORK_RETARGET_IO;
                memcpy((void*)&mailbox.request,&request,sizeof(request));DCStoreRange((void*)&mailbox.request,32);
                return 3;
            }
            state.durable=state.phase==FORK_NONE || state.durable;
            state.fast=true;state.snapshot=v;state.newRun=s.run;state.restoreActions=0;
            if(s.sent[0]||s.sent[1]||s.response.ackChunk){
                // The writer invalidates both shared descriptors before returning
                // ownership; otherwise an old chunk 1 would alias the rewound tail.
                MsTraceRequest rewind={MS_TRACE_MAGIC,MS_TRACE_VERSION,s.response.nonce,++s.request,
                    MS_TRACE_REWIND,s.run,s.parentChunk,s.capabilities};
                state.phase=FORK_REWIND_IO;
                memcpy((void*)&mailbox.request,&rewind,32);DCStoreRange((void*)&mailbox.request,32);
            }else state.phase=FORK_REWIND_READY;
            return 3;
        }
    }
    const bool retry=state.queueBlocked && state.phase==FORK_PUBLISHING && state.refusedSequence==s.request &&
        s.response.ackRequest==s.request && s.response.error==MS_TRACE_BUSY && queueCapacityReady(s.run);
    if(state.phase==FORK_PUBLISHING && (!state.queueBlocked||retry) && !state.canceled && !state.error &&
       !state.durable && state.ownsLoad && state.newRun==s.run && newRun && newRun!=s.run &&
       s.game==v.game && s.capabilities==v.capabilities && s.command==MS_TRACE_START &&
       s.response.phase==MS_TRACE_RECORDING && s.request==s.response.ackRequest && (!s.response.error||retry) &&
       !s.ending && !s.error && !s.finishPending && !s.publishFinish && s.request!=~0u &&
       GhostTraceBranchOwner::state.owner==&state){
        if(pendingFence()){service();return 2;}
        auto *pin=GhostCheckpoints::find(state.pins,v.prefix);
        if(!pin||!GhostCheckpoints::ready(*pin)||pin->references>=~0u-1||!state.pins.nextToken)return 0;
        const MsTraceBranch map={s.response.nonce,newRun,v.game,v.capabilities,v.prefix,pin->fence,kForkOwner,1,1,0};
        if(!MsTraceBranchValid(&map,MS_TRACE_BRANCH_FORK))return -1;
        const bool preserve=sourcePinned();
        const MsTraceBranchRequest b={MS_TRACE_BRANCH_MAGIC,MS_TRACE_BRANCH_VERSION,s.response.nonce,
            state.branchSequence,MS_TRACE_BRANCH_QUEUE,s.request+1,preserve?1u:0u,s.run};
        drainSpin();flushRandom();
        state.queueCanceled=state.queueBlocked=false;
        ++pin->references;state.retarget=v;state.queuedRun=newRun;state.restoreActions=0;state.phase=FORK_QUEUE_IO;
        memcpy((void*)&branchMailbox.payload,&map,sizeof(map));memcpy((void*)&branchMailbox.request,&b,sizeof(b));
        DCStoreRange((void*)&branchMailbox.payload,128);
        const MsTraceRequest request={MS_TRACE_MAGIC,MS_TRACE_VERSION,s.response.nonce,++s.request,MS_TRACE_CONTINUE,newRun,v.scene,v.capabilities};
        memcpy((void*)&mailbox.request,&request,sizeof(request));DCStoreRange((void*)&mailbox.request,32);
        return 1;
    }
    if(state.phase!=FORK_NONE)return 0;
    service();
    if (pendingFence()) return 2; // Finish all preserved source prefixes before transferring the banks.
    prepareNextRun(newRun);
    if (!fastPreparedRun(newRun, true)) return 0;
    auto&c=*checkpoints;
    // KEEP and RETIRE stay latched after the writer acknowledges a closed file.
    if(!s.run||s.request!=s.response.ackRequest||(s.ending&&s.response.phase==MS_TRACE_RECORDING)||s.error||s.response.error||pendingFence()||v.game!=s.game||v.capabilities!=s.capabilities||
       (s.response.phase!=MS_TRACE_RECORDING&&s.response.phase!=MS_TRACE_SAVED&&s.response.phase!=MS_TRACE_DISCARDED&&s.response.phase!=MS_TRACE_IDLE))return 0;
    auto*p=GhostCheckpoints::find(c.pins,v.prefix);if(!p||!GhostCheckpoints::ready(*p))return 0;
    DCInvalidateRange((void*)&branchMailbox.response,32);MsTraceBranchResponse response;memcpy(&response,(const void*)&branchMailbox.response,32);
    DCInvalidateRange((void*)&branchMailbox.request,32);const unsigned previous=branchMailbox.request.sequence;
    if(response.magic!=MS_TRACE_BRANCH_MAGIC||response.version!=MS_TRACE_BRANCH_VERSION||response.bootNonce!=s.response.nonce||
       response.ack!=previous||previous==~0u||s.request==~0u||!GhostTraceBranchOwner::claim(&branchMailbox,s.response.nonce,&c))return 0;
    if(!GhostCheckpoints::retainLoad(c.pins,slot,generation,c.load)){GhostTraceBranchOwner::release(&branchMailbox,s.response.nonce,&c);return -1;}
    c.ownsLoad=true;c.snapshot=v;c.newRun=newRun;c.oldRun=s.run;c.atomicRequest=s.request+1;c.branchSequence=previous+1;
    c.error=c.restoreActions=0;c.canceled=c.durable=c.queueBlocked=false;c.fast=true;
    if(!GhostCheckpoints::forkIssued(c.pins,c.load,newRun)){releaseFork();GhostTraceBranchOwner::release(&branchMailbox,s.response.nonce,&c);c.fast=false;return -1;}
    MsTraceBranch map={s.response.nonce,newRun,v.game,v.capabilities,v.prefix,p->fence,kForkOwner,1,1,0};
    if(!MsTraceBranchValid(&map,MS_TRACE_BRANCH_FORK)){releaseFork();GhostTraceBranchOwner::release(&branchMailbox,s.response.nonce,&c);c.fast=false;return -1;}
    drainSpin();flushRandom();
    if(!GhostSpinObservation::uninstall(GhostSpinObservation::RECORD)){releaseFork();GhostTraceBranchOwner::release(&branchMailbox,s.response.nonce,&c);c.fast=false;return 0;}
    c.phase=FORK_FAST_PENDING;s.spinInstalled=false;
    MsTraceBranchRequest branch={MS_TRACE_BRANCH_MAGIC,MS_TRACE_BRANCH_VERSION,s.response.nonce,c.branchSequence,MS_TRACE_BRANCH_ASYNC_CONTINUE,c.atomicRequest,sourcePinned()?1u:0u,s.run};
    memcpy((void*)&branchMailbox.payload,&map,96);memcpy((void*)&branchMailbox.request,&branch,32);DCStoreRange((void*)&branchMailbox.payload,128);
    const MsTraceRequest request={MS_TRACE_MAGIC,MS_TRACE_VERSION,s.response.nonce,c.atomicRequest,MS_TRACE_CONTINUE,newRun,v.scene,v.capabilities};
    s.request=c.atomicRequest;memcpy((void*)&mailbox.request,&request,32);DCStoreRange((void*)&mailbox.request,32);
    return 1;
}
namespace { void dropRamBank(); }
void stopFastContinuation(){
    dropRamBank();
    if(!checkpoints||!checkpoints->fast){if(continuationPending())cancelContinuation();reset();return;}
    auto&c=*checkpoints;c.canceled=true;
    if(c.phase!=FORK_FAST_PENDING&&c.phase!=FORK_QUEUE_IO){s.ending=MS_TRACE_RELEASE;c.phase=FORK_UNTRACKED;}
}
bool fastContinuationUntracked(){return checkpoints&&checkpoints->fast&&checkpoints->canceled;}
bool continuationPublicationPending(){return checkpoints&&checkpoints->fast&&checkpoints->phase!=FORK_NONE&&!checkpoints->durable;}
bool continuationBackgroundPending(){return bufferingRam() || (checkpoints&&checkpoints->fast&&(checkpoints->phase==FORK_PUBLISHING||checkpoints->phase==FORK_UNTRACKED));}
bool beginContinuation(const CheckpointSnapshot&v,unsigned slot,unsigned generation,unsigned newRun){
    if(!checkpoints||!v.magic||!checkpointValid(v)||!newRun||
       (newRun==v.prefix.run&&s.response.nonce==v.prefix.nonce)||!bootReady||
       (s.game&&v.game!=s.game)||(s.command==MS_TRACE_START&&!s.ordinary))return false;
    auto&c=*checkpoints;if(c.phase!=FORK_NONE)return c.newRun==newRun&&MsTracePrefixSame(&c.snapshot.prefix,&v.prefix);
    if(slot<GhostCheckpoints::kSlots){
        if(!GhostCheckpoints::retainLoad(c.pins,slot,generation,c.load))return false;
    }else{
        if(slot!=GhostCheckpoints::kSlots||!generation||!importCheckpoint(v))return false;
        if(!GhostCheckpoints::retainPrefixLoad(c.pins,v.prefix,c.load)){
            GhostCheckpoints::abandon(c.pins);return false;
        }
        GhostCheckpoints::abandon(c.pins);
    }
    if(!MsTracePrefixSame(&c.load.prefix,&v.prefix)){GhostCheckpoints::releaseLoad(c.pins,c.load);return false;}
    drainSpin();c.ownsLoad=true;c.snapshot=v;c.newRun=newRun;c.branchSequence=c.error=c.restoreActions=0;c.canceled=false;c.phase=FORK_FENCE;
    flushRandom();checkpointPoll();return true;
}
int continuationStatus(){
    if(!checkpoints||checkpoints->phase==FORK_NONE)return -1;
    if(checkpoints->fast){
        poll();pollFastContinuation();
        if(checkpoints->error)return -1;
        return (checkpoints->phase==FORK_FAST_READY||checkpoints->phase==FORK_REWIND_READY||checkpoints->phase==FORK_REWIND_ACKED)&&!checkpoints->canceled?1:0;
    }
    if(checkpoints->phase==FORK_READY){
        if(s.run==checkpoints->newRun&&s.command==MS_TRACE_START&&s.response.phase==MS_TRACE_RECORDING&&
           s.request==s.response.ackRequest&&!s.ending&&!s.error&&GhostMemory::ready())return 1;
        forkFailed(MS_TRACE_BAD_SOURCE);return -1;
    }return checkpoints->phase==FORK_FAILED?-1:0;
}
bool continuationPending(){return checkpoints&&checkpoints->phase!=FORK_NONE;}
unsigned continuationRun(){return checkpoints?checkpoints->newRun:0;}
namespace {
void appendRestoreMarker(const CheckpointSnapshot &v,unsigned actions) {
    s.frame=v.prefix.frame;s.tick=v.prefix.tick;s.stageEmitted=s.stageStart.words[7];beginAttempt();
    unsigned char marker[MS_TRACE_CONTINUATION_BYTES];MsTracePut(marker,1);MsTracePut(marker+4,MS_TRACE_CONTINUATION_RUN_FLAGS);MsTracePut(marker+8,actions);
    MsTracePut(marker+12,v.prefix.nonce);MsTracePut(marker+16,v.prefix.run);MsTracePut(marker+20,v.prefix.chunk);
    MsTracePut(marker+24,v.prefix.checksum);MsTracePut(marker+28,*reinterpret_cast<volatile const unsigned*>(SUSAMUNE_ADDR_LIBC_RAND_SEED));
    s32 qf=0;const bool timed=gQFTTimer.currentQf(&qf)&&qf>=0;
    MsTracePut(marker+32,timed?static_cast<unsigned>(qf):0);MsTracePut(marker+36,gQFTTimer.attemptSerial());
    MsTracePut(marker+40,GhostStageContext::generation());MsTracePut(marker+44,timed?MS_TRACE_CONTINUATION_QF_VALID:0);
    append(MS_TRACE_CONTINUATION,marker,sizeof(marker));
}
void finishForkOwnership(CheckpointController &c) {
    if(c.fast&&!c.durable)c.phase=FORK_PUBLISHING;
    else{releaseFork();c.phase=FORK_NONE;c.fast=false;c.snapshot={};}
}
State *parkedState() {
    return reinterpret_cast<State *>(buffer(ramBank.bank)+kRamBankPayload);
}
void swapRamContexts() {
    static_assert(sizeof(State)%sizeof(unsigned)==0,"PPC producer state word layout");
    // Neither the CPU writer nor the ARM consumer owns the reserved tail.
    State *saved=parkedState();const bool irq=OSDisableInterrupts();
    unsigned char *live=reinterpret_cast<unsigned char*>(&s);
    unsigned char *old=reinterpret_cast<unsigned char*>(saved);
    for(unsigned i=0;i<sizeof(State);i+=4){
        unsigned value;memcpy(&value,live+i,4);memcpy(live+i,old+i,4);memcpy(old+i,&value,4);
    }
    OSRestoreInterrupts(irq);
}
void dropRamBank() {
    if(!bufferingRam())return;
    GhostSpinObservation::uninstall(GhostSpinObservation::RECORD);
    memcpy(&s,parkedState(),sizeof(s));ramBank.phase=RAM_BANK_IDLE;
}
void serviceRamBank() {
    const bool failedCapture=s.error!=0;
    const unsigned proposed=s.run;
    ramBank.phase=RAM_BANK_STORAGE;swapRamContexts();
    service();
    const int ready=continuationStatus();
    if(!ready&&!failedCapture&&checkpoints->phase!=FORK_REWIND_REFUSED){swapRamContexts();ramBank.phase=RAM_BANK_CAPTURE;return;}
    if(ready!=1||failedCapture){
        ramBank.phase=RAM_BANK_IDLE;
        cancelContinuation();
        reset();
        GhostRecording::ramWriterFailed(proposed);
        return;
    }
    auto &c=*checkpoints;const MsTraceResponse response=s.response;
    const unsigned request=s.request;
    finishForkOwnership(c);
    swapRamContexts();ramBank.phase=RAM_BANK_IDLE;
    s.request=request;s.response=response;
    // Both backends take chunk one from bank zero. The other bank can hold
    // the provisional prefix while the old writer is still using bank zero.
    if(ramBank.bank){
        memcpy(buffer(0),buffer(1),s.used[1]);s.used[0]=s.used[1];s.hash[0]=s.hash[1];
        s.first[0]=s.first[1];s.last[0]=s.last[1];s.used[1]=0;s.hash[1]=2166136261u;s.active=0;
    }
    memset((void*)&mailbox.chunks,0,sizeof(mailbox.chunks));DCStoreRange((void*)&mailbox.chunks,64);
}
}
unsigned bufferRamContinuation(const CheckpointSnapshot &v) {
    if(!checkpoints||!v.magic||ramBank.phase==RAM_BANK_STORAGE||s.publishFinish||s.finishPending||s.error)return 0;
    auto &c=*checkpoints;
    const auto &expected=(c.phase==FORK_QUEUE_IO||c.phase==FORK_RETARGET_IO)?c.retarget:c.snapshot;
    if(c.canceled||c.error||!MsTracePrefixSame(&v.prefix,&expected.prefix))return 0;
    const unsigned run=c.phase==FORK_QUEUE_IO?c.queuedRun:c.newRun;
    if(!run||!continuationPending()||c.phase==FORK_UNTRACKED||c.phase==FORK_DISCARD||c.phase==FORK_FAILED||c.phase==FORK_PUBLISHING)return 0;
    unsigned bank=ramBank.bank;
    if(!bufferingRam()){
        const bool replacingTail = (c.phase == FORK_REWIND_IO || c.phase == FORK_RETARGET_IO) && !sourcePinned();
        const unsigned acknowledged = replacingTail && s.response.phase == MS_TRACE_RECORDING &&
            !s.response.error && s.response.ackRequest + 1 == s.request ? s.response.ackChunk : 0;
        for (bank = 0; bank < 2; ++bank) {
            if (!s.used[bank] && !s.sealed[bank] && !s.sent[bank]) break;
            // A rewind drops the unpinned child suffix. ARM still owns every
            // posted chunk after the last acknowledgement, even when we rewind.
            if (replacingTail && s.sent[bank] <= acknowledged) break;
        }
        if (bank == 2) return 0;
        ramBank.bank = bank;
        State *parked = parkedState();
        memcpy(parked, &s, sizeof(s));
        parked->used[bank] = parked->sealed[bank] = parked->sent[bank] = 0;
        ramBank.phase = RAM_BANK_CAPTURE;
    }
    // An immediate retry of this exact prefix can replace the private suffix.
    const bool automatic=s.automatic;const MsTraceResponse identity=s.response;
    if(!initializeCapture(run,v.scene,false)){dropRamBank();return 0;}
    s.response=identity;s.response.phase=MS_TRACE_RECORDING;s.response.error=s.response.ackChunk=0;
    s.command=MS_TRACE_START;s.ordinary=true;s.automatic=automatic;s.active=bank;
    s.parentNonce=v.prefix.nonce;s.parentRun=v.prefix.run;s.parentChunk=v.prefix.chunk;
    s.runFlags=MS_TRACE_CONTINUATION_RUN_FLAGS;
    appendRestoreMarker(v,c.restoreActions);
    if(s.error){dropRamBank();return 0;}
    return run;
}
bool ramContinuationBuffered(){return bufferingRam();}
bool commitContinuation(){
    if(!checkpoints||checkpoints->canceled||continuationStatus()!=1)return false;auto&c=*checkpoints;
    if (c.phase==FORK_REWIND_READY || c.phase==FORK_REWIND_ACKED) {
        const MsTraceResponse accepted=s.response;
        const bool automatic=s.automatic;
        if (!initializeCapture(c.newRun,c.snapshot.scene,false)) return false;
        s.response=accepted;s.ordinary=true;s.automatic=automatic;s.command=MS_TRACE_START;
        s.parentNonce=c.snapshot.prefix.nonce;s.parentRun=c.snapshot.prefix.run;s.parentChunk=c.snapshot.prefix.chunk;
        s.runFlags=MS_TRACE_CONTINUATION_RUN_FLAGS;
    }
    appendRestoreMarker(c.snapshot,c.restoreActions);
    finishForkOwnership(c);
    return !s.error;
}
void cancelContinuation(){
    dropRamBank();
    if(!checkpoints||checkpoints->phase==FORK_NONE)return;
    if(checkpoints->phase==FORK_REWIND_READY||checkpoints->phase==FORK_REWIND_REFUSED){
        checkpoints->phase=checkpoints->durable?FORK_NONE:FORK_PUBLISHING;
        checkpoints->fast=!checkpoints->durable;
        return;
    }
    if(checkpoints->phase==FORK_QUEUE_IO){checkpoints->queueCanceled=true;return;}
    if(checkpoints->fast){stopFastContinuation();return;}auto&c=*checkpoints;c.canceled=true;
    if(c.phase==FORK_FENCE||c.phase==FORK_FAILED){releaseFork();c.phase=FORK_NONE;return;}
    if(c.phase==FORK_READY){s.ending=MS_TRACE_KEEP;c.phase=FORK_DISCARD;}
    if(c.ownsLoad)GhostCheckpoints::releaseLoad(c.pins,c.load);
}
