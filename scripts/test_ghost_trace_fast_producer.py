"""Exercise atomic continuation ownership and fast practice fallback in the actual PPC producer."""
import ctypes as C
import struct
import unittest
import test_ghost_trace_producer as producer
import test_ghost_trace_warm_producer as warm

POST=r"""
API int fastLoad(unsigned slot,unsigned generation){return GhostRecording::prepareFastCheckpointLoad(snapshots[slot],slot,generation);}
API int restoreRam(unsigned slot,unsigned generation){
 GhostRecording::beginRamRestore();GhostRecording::noteContinuationAudio(1);
 GhostRecording::completeRamLoad(snapshots[slot],slot,generation,true);return GhostRecording::checkpointLoadRecorded();
}
API void setRecordingPreference(unsigned on){gSettings.enabled=on!=0;}
API void protectManaged(unsigned token){GhostRecording::protect(44,token);}
API int pendingManagedPB(unsigned token){return GhostRecording::protectedToken(token);}
API int selectManagedPB(unsigned token){return GhostRecording::selectForSave(token);}
API unsigned bankSubmission(unsigned bank){return GhostTrace::s.sent[bank&1u];}
API int bufferedRam(){return GhostTrace::ramContinuationBuffered();}
API int fastLoadReady(unsigned slot,unsigned generation){return GhostRecording::checkpointLoadReady(snapshots[slot],slot,generation);}
API int loadRecorded(){return GhostRecording::checkpointLoadRecorded();}
API int branchOwnerHeld(){return GhostTraceBranchOwner::state.owner!=nullptr;}
API unsigned currentFailure(){return GhostTrace::failure(GhostTrace::ownedRun());}
API unsigned hasSpinObserver(){return GhostTrace::s.spinInstalled;}
API unsigned initialParent(unsigned n){return n==0?GhostTrace::s.parentNonce:n==1?GhostTrace::s.parentRun:GhostTrace::s.parentChunk;}
API int untracked(){return GhostTrace::fastContinuationUntracked();}
API int strictCheckpoint(){GhostTrace::CheckpointSnapshot v;return GhostRecording::captureCheckpoint(v);}
API int manualSave(unsigned slot, unsigned generation) {
    GhostRecording::CheckpointSave transaction;
    GhostTrace::CheckpointSnapshot snapshot;
    if (!transaction.capture(snapshot, true) || !GhostTrace::checkpointValid(snapshot) ||
        !transaction.commit(slot, generation)) return 0;
    snapshots[slot] = snapshot;
    return snapshot.magic ? 1 : 2;
}
static GhostTrace::CheckpointSnapshot heldCandidate;
API int captureForeign(){return GhostRecording::captureCheckpoint(heldCandidate)&&heldCandidate.magic;}
API int commitForeign(unsigned slot,unsigned generation){
    if(!GhostRecording::checkpointSaved(slot,generation,true))return 0;
    snapshots[slot]=heldCandidate;return 1;
}
API int abandonManual(){
    GhostTrace::CheckpointSnapshot out={};
    GhostRecording::CheckpointSave tx;return tx.capture(out,true)&&!out.magic;
}
API int exhaustPins(){
    auto &pins=GhostTrace::checkpoints->pins;
    for(unsigned i=0;i<GhostCheckpoints::kPins;++i){
        auto p=snapshots[0].prefix;p.generation+=100+i;p.run+=20+i;
        if(!GhostCheckpoints::capture(pins,p,0))break;
        GhostCheckpoints::abandon(pins);
    }
    unsigned busy=0;for(const auto&p:pins.pins)busy+=p.phase!=GhostCheckpoints::EMPTY;
    return busy;
}
API int publicationPending(){return GhostTrace::continuationPublicationPending();}
API unsigned finishedForPublication(){return GhostTrace::s.publishFinish;}
API int managedSelection(){char name[48];return GhostRecording::copySelection(name,sizeof(name),nullptr);}
API unsigned selectedToken(){char name[48];unsigned token=0;GhostRecording::copySelection(name,sizeof(name),&token);return token;}
API int exportForSave(void*out){unsigned owner,token;return GhostRecording::exportManifest(out,0,"Default",&owner,&token);}
API int saveStarted(unsigned token){return GhostRecording::publicationStarted(token,77);}
API void saveCompleted(){GhostRecording::publicationResult(77,true);}
API int ownsManagedSession(){return GhostRecording::ownsSession();}
API void sealPendingBlock(){GhostTrace::seal();GhostTrace::service();}
API void serviceOnly(){GhostTrace::service();}
API void failedFence(){auto&pins=GhostTrace::checkpoints->pins;auto&p=pins.pins[pins.slots[0].pin];p.phase=GhostCheckpoints::FAILED;p.error=MS_TRACE_IO;}
"""

class FastProducerTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  previous=producer.POST;previous_arm=producer.ARM;producer.POST+=POST
  producer.ARM+=r"""
__declspec(dllexport) void clusterBytes(unsigned bytes){testClusterBytes=bytes;}
__declspec(dllexport) unsigned retargetIo(unsigned i){const unsigned values[]={openCalls,readCalls,writeBytes,fixtureCloseCalls,fixtureStatCalls,fixtureSeekCalls};return values[i];}
__declspec(dllexport) int seedRetargetCollision(unsigned temporary){
    char path[160];FIL f;UINT done;
    if(!branchPath(path,&WRITER->prepare.link.branch))return 0;
    if(temporary)strcpy(path+strlen(path)-4,branchTemporary);
    return f_open_char(&f,path,FA_WRITE|FA_CREATE_NEW)==FR_OK&&f_write(&f,"keep",4,&done)==FR_OK&&
           done==4&&f_close(&f)==FR_OK;
}
__declspec(dllexport) unsigned previousDiagnostic(unsigned field){
    const struct TracePrevious*p=PREVIOUS;
    const unsigned values[]={p->link.phase,p->retiring.phase,p->failed,p->link.open,p->retiring.run};
    return field<5?values[field]:0;
}
__declspec(dllexport) unsigned fastDiagnostic(unsigned n){unsigned values[]={WRITER->prepare.phase,WRITER->prepare.link.phase,WRITER->retiring.phase,WRITER->branchResponse.status,GhostTraceStoragePending(),GhostTraceBackgroundPending(),WRITER->prepare.permitSequence,WRITER->prepare.permitReady,WRITER->request.operation};return n<9?values[n]:0;}
"""
  try:warm.WarmProducerTests.setUpClass.__func__(cls)
  finally:producer.POST=previous;producer.ARM=previous_arm
  for name in ('fastLoad','fastLoadReady','manualSave'):getattr(cls.producer,name).argtypes=[C.c_uint,C.c_uint]
  cls.producer.initialParent.restype=cls.producer.selectedToken.restype=C.c_uint
  cls.producer.exportForSave.argtypes=[C.c_void_p]
 setUp=warm.WarmProducerTests.setUp
 pump=warm.WarmProducerTests.pump
 response=warm.WarmProducerTests.response
 data=warm.WarmProducerTests.data
 file=warm.WarmProducerTests.file
 def setUp(self):
  warm.WarmProducerTests.setUp(self);self.pump(12)
  self.assertEqual(self.producer.record(10,40,100),1);self.assertEqual(self.producer.save(0,11),1);self.pump(12)
  self.assertEqual(self.producer.ready(0),1);self.old=self.producer.run()
  self.payload=bytes(C.string_at(self.producer.buffer(0),256))
 def words(self,p):return struct.unpack('<8I',C.string_at(p,32))
 def begin(self):
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.primary=self.words(self.producer.request());self.side=self.words(self.producer.branch()+96)
  self.assertEqual(self.primary[4],8);self.assertEqual(self.side[4:8],(5,self.primary[3],1,self.old))
  self.child=self.primary[5];self.assertNotEqual(self.child,self.old)
  self.assertEqual(self.producer.run(),self.old);self.assertEqual(self.producer.branchOwnerHeld(),1)
  self.assertEqual(bytes(C.string_at(self.producer.buffer(0),256)),self.payload)
 def receipt(self,status=0x100,owner=None,primary_error=0,phase=2,ack=None,atomic=None,old=None):
  if owner is None:owner=self.child
  if ack is None:ack=self.primary[3]
  if atomic is None:atomic=self.primary[3]
  if old is None:old=self.old
  r=(C.c_uint*16)(0x4d535452,4,0x12345678,ack,phase,primary_error,0,64,*([0]*8))
  b=(C.c_uint*8)(0x4d534742,1,0x12345678,self.side[3],status,owner,atomic,old)
  self.producer.receipts(r,self.arm.fence(),b);self.producer.step()
 def accepted(self):
  self.begin();self.receipt();self.assertEqual(self.producer.fastLoad(0,11),1)
  self.assertEqual(self.producer.run(),self.child);self.assertEqual(self.producer.recording(),0)
 def test_atomic_owner_ack_is_required_before_bank_reuse(self):
  self.begin();self.receipt(atomic=self.primary[3]+1)
  self.assertEqual(self.producer.run(),self.old)
  self.assertEqual(bytes(C.string_at(self.producer.buffer(0),256)),self.payload)
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.receipt();self.assertEqual(self.producer.fastLoad(0,11),1)
  self.assertEqual(self.producer.run(),self.child)
 def test_commit_records_continuation_while_publication_stays_owned(self):
  self.accepted();self.assertEqual(self.producer.commit(),1);self.assertEqual(self.producer.loadRecorded(),1)
  self.assertEqual(self.producer.publicationPending(),1);self.assertEqual(self.producer.branchOwnerHeld(),1)
  self.assertEqual(self.producer.record(11,44,300),1)
  data=C.string_at(self.producer.buffer(0),60)
  self.assertEqual(struct.unpack_from('>HHII',data),(27,48,10,40))
  self.assertEqual(struct.unpack_from('>4I',data,24),(0x12345678,self.old,1,struct.unpack('<24I',C.string_at(self.producer.snapshot(0),96))[9]))
  self.assertEqual([self.producer.initialParent(i) for i in range(3)],[0x12345678,self.old,1])
 def test_unacknowledged_fast_load_never_reports_ready(self):
  self.begin()
  for _ in range(4):
   self.assertEqual(self.producer.fastLoad(0,11),0)
   self.assertEqual(self.producer.fastLoadReady(0,11),0)
  self.receipt()
  self.assertEqual(self.producer.fastLoadReady(0,11),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.loadRecorded(),1)

 def test_canceled_request_cannot_start_recording_when_the_ack_arrives(self):
  self.begin();self.producer.cancel();self.receipt()
  self.assertEqual(self.producer.run(),self.child)
  self.assertEqual(self.producer.recording(),0);self.assertEqual(self.producer.untracked(),1)
  self.assertEqual(self.words(self.producer.request())[4:6],(5,self.child))
  self.assertEqual(self.producer.record(11,44,999),0)

 def test_busy_refusal_uses_the_same_source_and_child_in_durable_fallback(self):
  self.begin();self.receipt(status=8,owner=0,primary_error=8)
  self.assertEqual(self.producer.run(),self.old)
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.producer.phase(),1)
  self.producer.step()
  self.assertEqual(self.producer.phase(),2)
  self.assertEqual(self.words(self.producer.request())[4],2)
  self.assertEqual(self.producer.untracked(),0)
  self.assertEqual(self.producer.fastLoadReady(0,11),0)

 def test_protocol_refusal_preserves_the_still_owned_live_writer(self):
  self.begin();self.receipt(status=3,owner=0,primary_error=3)
  self.assertEqual(self.producer.fastLoad(0,11),-1)
  self.assertEqual(self.producer.fastLoadReady(0,11),0)
  self.producer.cancel();self.producer.step()
  self.assertEqual(self.producer.recording(),1)
  self.assertEqual(self.producer.metadataRun(),self.old)
  self.assertEqual(self.producer.record(11,44,300),1)

 def test_storage_failure_is_not_reported_as_a_ready_recorded_load(self):
  self.accepted();self.receipt(status=2)
  self.assertEqual(self.producer.fastLoad(0,11),-1)
  self.assertEqual(self.producer.fastLoadReady(0,11),0)
  self.producer.cancel()
  self.assertEqual(self.producer.loadRecorded(),0)
  self.assertEqual(self.producer.recording(),0)

 def test_repeated_private_child_rewinds_without_storage_or_run_id_change(self):
  self.accepted();self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.record(11,44,300),1)
  sequence=self.producer.requestSequence()
  self.assertEqual(self.producer.fastLoad(0,11),1)
  self.producer.cancel()
  self.assertEqual(self.producer.record(12,48,301),1)
  self.assertEqual(self.producer.fastLoad(0,11),1)
  self.assertEqual(self.producer.fastLoadReady(0,11),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.requestSequence(),sequence)
  self.assertEqual(self.producer.run(),self.child)
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual(self.producer.loadRecorded(),1)
  self.assertEqual((self.producer.frame(),self.producer.tick()),(10,40))
  self.assertEqual(self.producer.record(11,44,400),1)
  self.receipt(status=0)
  self.assertEqual(self.producer.fastLoad(0,11),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.requestSequence(),sequence)
  self.assertEqual(self.producer.publicationPending(),0)

 def test_posted_child_chunk_requires_arm_ack_before_rewinding(self):
  self.accepted();self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.record(11,44,300),1)
  self.producer.sealPendingBlock()
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.words(self.producer.request())[4],9)
  self.assertEqual(self.producer.fastLoadReady(0,11),0)

 def test_finish_stops_at_original_boundary_until_map_is_durable(self):
  self.accepted();self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.record(11,44,300),1);self.assertEqual(self.producer.finishManaged(),1)
  self.producer.next_frame();self.assertEqual(self.producer.finishedForPublication(),1)
  self.assertEqual(self.producer.endingValue(),0);self.assertEqual(self.producer.record(12,48,999),0)
  self.receipt(status=0);self.assertEqual(self.producer.branchOwnerHeld(),0)
  self.producer.next_frame();self.assertEqual(self.producer.endingValue(),2)
  self.assertEqual((self.producer.frame(),self.producer.tick()),(11,44))
 def test_busy_restore_preserves_an_already_finished_attempt(self):
  self.accepted();self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.record(11,44,300),1);self.assertEqual(self.producer.finishManaged(),1)
  self.producer.next_frame();self.assertEqual(self.producer.finishedForPublication(),1)
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.producer.fastLoadReady(0,11),0)
  self.assertEqual(self.producer.endingValue(),0)
  self.receipt(status=0);self.producer.next_frame()
  self.assertEqual(self.producer.endingValue(),2)

 def test_finished_attempt_survives_warp_and_reset_before_durable_map(self):
  self.accepted();self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.record(11,44,300),1);self.assertEqual(self.producer.finishManaged(),1)
  self.producer.next_frame();self.assertEqual(self.producer.finishedForPublication(),1)
  self.assertEqual(self.producer.start(),0);self.producer.stop()
  self.assertEqual(self.producer.endingValue(),0);self.assertEqual(self.producer.branchOwnerHeld(),1)
  self.assertEqual(self.producer.record(12,48,999),0)
  self.receipt(status=0);self.producer.next_frame()
  self.assertEqual(self.producer.endingValue(),2)
  self.assertEqual((self.producer.frame(),self.producer.tick()),(11,44))
 def test_legacy_load_during_publication_never_appends_a_discontinuous_frame(self):
  self.accepted();self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.untrackedLoad(1),1)
  self.assertEqual(self.producer.recording(),0)
  self.assertEqual(self.producer.record(12,48,400),0)
  self.assertEqual(self.producer.ready(0),1)

 def test_ram_save_while_metadata_is_pending_keeps_an_exact_checkpoint(self):
  self.accepted();self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.recording(),1)
  self.assertEqual(self.producer.manualSave(1,12),1)
  self.assertEqual(self.producer.untracked(),0);self.assertEqual(self.producer.branchOwnerHeld(),1)
  self.assertEqual(self.producer.recording(),1)
  self.assertEqual(self.producer.ready(0),1)
  self.assertEqual(self.producer.ready(1),0)
  self.assertEqual(self.producer.owned(self.child),1)
 def test_manual_second_save_keeps_busy_recording_and_earlier_checkpoints(self):
  self.accepted()
  self.assertEqual(self.producer.commit(),1)
  self.receipt(status=0)
  self.assertEqual(self.producer.publicationPending(),0)
  self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.save(1,12),1)
  self.assertEqual(self.producer.record(12,48,301),1)
  # The first checkpoint's sealed bank is still awaiting an ARM receipt.
  self.assertEqual(self.producer.save(2,13),0)
  self.assertEqual(self.producer.recording(),1)
  self.assertEqual(self.producer.pinrefs(),2)
  self.assertEqual(self.producer.manualSave(2,13),2)
  self.assertEqual(C.string_at(self.producer.snapshot(2),96),bytes(96))
  self.assertEqual(self.producer.recording(),1)
  self.assertEqual(self.producer.record(13,52,302),1)
  self.assertEqual(self.producer.pinrefs(),2)
  self.assertEqual(self.producer.ready(0),1)
  self.assertEqual(self.producer.ready(1),0)
  self.assertEqual(self.producer.owned(self.child),1)
 def test_ram_saves_never_consume_another_transactions_checkpoint_candidate(self):
  keep=C.string_at(self.producer.snapshot(0),96)
  self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.captureForeign(),1)
  self.assertEqual(self.producer.abandonManual(),1)
  self.assertEqual(self.producer.manualSave(1,12),2)
  self.assertEqual(self.producer.commitForeign(2,13),1)
  self.assertEqual(C.string_at(self.producer.snapshot(0),96),keep)
  self.assertEqual(C.string_at(self.producer.snapshot(1),96),bytes(96))
  self.assertEqual(self.producer.recording(),1)

 def test_full_pin_table_still_accepts_every_ram_save_without_any_writer_progress(self):
  self.assertEqual(self.producer.exhaustPins(),8)
  self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.manualSave(1,12),2)
  self.assertEqual(self.producer.record(12,48,301),1)
  self.assertEqual(self.producer.manualSave(2,13),2)
  self.assertEqual(self.producer.ready(0),1)
  self.assertEqual(self.producer.manualSave(0,14),2)
  self.assertEqual(self.producer.pinrefs(),0)
  for slot in range(3):self.assertEqual(C.string_at(self.producer.snapshot(slot),96),bytes(96))
  self.assertEqual(self.producer.recording(),1)

 def test_matching_ram_pin_with_io_failure_refuses_the_load(self):
  self.producer.failedFence();self.assertEqual(self.producer.ready(0),-1)
  self.assertEqual(self.producer.fastLoad(0,11),-1)
  self.assertEqual(self.producer.fastLoadReady(0,11),0)
  self.assertEqual(self.producer.recording(),1)
 def test_warp_during_metadata_publication_does_not_wait_for_sd(self):
  self.accepted();self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.start(),0)
  self.assertEqual(self.producer.recording(),0);self.assertEqual(self.producer.untracked(),1)
  self.assertEqual(self.producer.branchOwnerHeld(),1);self.assertEqual(self.producer.ready(0),1)
 def test_invalid_sidecar_is_not_treated_as_recorder_busy(self):
  value=C.cast(self.producer.snapshot(0),C.POINTER(C.c_uint));value[1]=999
  self.assertEqual(self.producer.fastLoad(0,11),-1);self.assertEqual(self.producer.fastLoadReady(0,11),0)
  self.assertEqual(self.producer.run(),self.old);self.assertEqual(self.producer.recording(),1)

class FastIntegratedTests(unittest.TestCase):
 words=FastProducerTests.words
 @classmethod
 def setUpClass(cls):FastProducerTests.setUpClass.__func__(cls)
 setUp=FastProducerTests.setUp
 pump=warm.WarmProducerTests.pump
 response=warm.WarmProducerTests.response
 data=warm.WarmProducerTests.data
 file=warm.WarmProducerTests.file
 def atomic(self):
  old=self.producer.run();self.background_enabled=False
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(struct.unpack('<8I',C.string_at(self.producer.request(),32))[4],8)
  self.pump(1);self.assertEqual(self.producer.fastLoad(0,11),1)
  child=self.producer.run();self.assertNotEqual(child,old)
  self.assertEqual(self.producer.commit(),1);self.assertEqual(self.producer.loadRecorded(),1)
  return old,child
 def complete(self):
  self.background_enabled=True;history=[]
  for _ in range(100):
   self.producer.next_frame();self.pump()
   state=[self.arm.fastDiagnostic(i) for i in range(9)]
   if not history or history[-1]!=state:history.append(state)
   if self.response()[4]==4:return
  self.fail(f'child completion remained blocked: response={self.response()} PPCphase={self.producer.phase()} pub={self.producer.publicationPending()} command={self.producer.commandValue()} ending={self.producer.endingValue()} finished={self.producer.finishedForPublication()} history={history}')
 def test_actual_atomic_same_parent_finishes_graph_then_child(self):
  parent,child=self.atomic();self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.pump(5)
  self.assertEqual(self.producer.publicationPending(),1);self.assertNotEqual(self.response()[4],4)
  self.complete();self.assertTrue(self.file(parent));data=self.file(child);self.assertTrue(data)
  header=struct.unpack('>16I',data[:64]);self.assertEqual(header[9:15],(0x23,0x50525631,0x42524348,0x12345678,parent,1))
  self.assertTrue(self.data(f'ref_12345678_{child:08X}_464F524B_00000001_00000001.msgb'))
  self.assertEqual(self.producer.branchOwnerHeld(),0);self.assertEqual(self.producer.ready(0),1)
 def nested_pinned_load(self,slot):
  parent,first=self.atomic()
  self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.manualSave(1,12),1)
  self.assertEqual(self.producer.bulk(22,3200),1)
  self.producer.background();self.pump(16)
  self.assertEqual(self.producer.ready(1),1)
  self.assertEqual(self.producer.fastLoad(slot,11+slot),0)
  self.assertEqual(self.words(self.producer.branch()+96)[4],7)
  self.pump()
  self.assertEqual(self.producer.fastLoad(slot,11+slot),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.loadRecorded(),1)
  self.assertTrue(self.arm.previousDiagnostic(0))
  return parent,first,self.producer.run()

 def branch_parent(self,run):
  edge=self.data(f'ref_12345678_{run:08X}_464F524B_00000001_00000001.msgb')
  return struct.unpack_from('>I',edge,36)[0] if edge else None

 def test_nested_restore_preserves_both_slots_and_their_published_edges(self):
  for slot in (0,1):
   with self.subTest(slot=slot):
    self.setUp()
    root,first,second=self.nested_pinned_load(slot)
    self.assertEqual(self.producer.record(12,48,301),1)
    self.assertEqual(self.producer.finishManaged(),1)
    self.complete()
    self.assertEqual((self.producer.ready(0),self.producer.ready(1)),(1,1))
    self.assertTrue(self.file(root));self.assertTrue(self.file(first));self.assertTrue(self.file(second))
    self.assertEqual(self.branch_parent(first),root)
    self.assertEqual(self.branch_parent(second),first if slot else root)
    self.assertEqual(self.arm.previousDiagnostic(0),0)
    self.assertEqual(self.arm.guards(),1)

 def three_pinned_loads(self):
  parent,first,second=self.nested_pinned_load(1)
  self.assertEqual(self.producer.record(12,48,711),1)
  self.assertEqual(self.producer.manualSave(2,13),1)
  self.assertEqual(self.producer.bulk(22,3200),1)
  self.producer.background();self.pump(18)
  self.assertEqual(self.producer.ready(2),1)
  self.assertEqual(self.producer.fastLoad(2,13),0)
  self.assertEqual(self.words(self.producer.branch()+96)[4],7)
  self.pump()
  self.assertEqual(self.producer.fastLoad(2,13),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual([self.producer.ready(i) for i in range(3)],[1,1,1])
  third=self.producer.run()
  self.assertEqual(self.branch_parent(first),None)
  self.assertEqual(self.branch_parent(second),None)
  return parent,first,second,third

 def test_all_three_slots_restore_before_first_map_finishes(self):
  parent,first,second,third=self.three_pinned_loads()
  self.assertEqual(self.producer.record(13,52,714),1)
  self.assertEqual(self.producer.finishManaged(),1);self.complete()
  self.assertEqual([self.branch_parent(r) for r in (first,second,third)],[parent,first,second])
  self.assertEqual(self.producer.managedSelection(),1)
  self.assertEqual(self.arm.guards(),1)

 def saturated_load(self):
  chain=self.three_pinned_loads()
  self.assertEqual(self.producer.record(13,52,714),1)
  self.assertEqual(self.producer.manualSave(2,14),1)
  self.producer.background();self.pump(18)
  self.assertEqual(self.producer.ready(2),1)
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.words(self.producer.branch()+96)[4],7)
  return chain

 def test_full_nested_queue_defers_fourth_graph_without_replacing_any_pin(self):
  parent,first,second,third=self.saturated_load()
  self.pump()
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.producer.run(),third)
  self.assertTrue(self.arm.previousDiagnostic(0))
  refused=self.words(self.producer.request())[3]
  for _ in range(10):
   self.pump()
   self.assertEqual(self.producer.fastLoad(0,11),0)
   self.assertEqual(self.words(self.producer.request())[3],refused)
  self.background_enabled=True
  self.wait_for_recorded_load(0,11)
  self.assertEqual(self.words(self.producer.request())[3],refused+1)
  self.assertEqual(self.branch_parent(first),parent)
  self.assertIsNone(self.branch_parent(second))
  self.assertEqual(self.producer.publicationPending(),1)
  fourth=self.producer.run()
  self.assertEqual(self.producer.record(11,44,715),1)
  self.assertEqual(self.producer.finishManaged(),1);self.complete()
  self.assertEqual([self.producer.ready(i) for i in range(3)],[1,1,1])
  self.assertEqual([self.branch_parent(r) for r in (first,second,third,fourth)],[parent,first,second,parent])
  self.assertEqual(self.arm.guards(),1)

 def test_older_kernel_without_capacity_receipt_does_not_repeat_the_refused_request(self):
  parent,first,second,third=self.saturated_load()
  self.pump()
  self.assertEqual(self.producer.fastLoad(0,11),0)
  refused=self.words(self.producer.request())[3]
  original=self.producer.prepareReceipt
  def old_receipt(pointer):
   words=list(struct.unpack('<8I',C.string_at(pointer,32)))
   words[5]&=~0x200
   original(C.create_string_buffer(struct.pack('<8I',*words)))
  self.producer.prepareReceipt=old_receipt
  self.background_enabled=True
  try:
   for _ in range(110):
    ready=self.producer.fastLoad(0,11)
    if self.words(self.producer.branch()+96)[4]==7:
     self.assertEqual(self.words(self.producer.branch()+96)[5],refused)
    if ready:
     self.assertEqual(ready,1);self.assertEqual(self.producer.commit(),1)
     break
    self.pump()
   else:self.fail('legacy durable fallback did not finish')
  finally:self.producer.prepareReceipt=original
  self.assertEqual(self.producer.record(11,44,717),1)
  self.assertEqual(self.producer.finishManaged(),1);self.complete()
  self.assertEqual([self.branch_parent(r) for r in (first,second,third,self.producer.run())],
                   [parent,first,second,parent])
  self.assertEqual(self.producer.managedSelection(),1)

 def test_canceled_load_refused_by_full_queue_resumes_original_recording(self):
  parent,first,second,third=self.saturated_load()
  self.producer.cancel()
  self.pump()
  self.assertEqual(self.producer.run(),third)
  self.assertEqual(self.producer.currentFailure(),0)
  self.assertEqual(self.producer.hasSpinObserver(),1)
  self.background_enabled=True;self.pump(85)
  self.assertEqual(self.producer.recording(),1)
  self.assertEqual(self.producer.currentFailure(),0)
  self.assertEqual(self.producer.publicationPending(),0)
  self.assertEqual(self.producer.record(14,56,716),1)
  self.assertEqual(self.producer.finishManaged(),1);self.complete()
  self.assertEqual([self.branch_parent(r) for r in (first,second,third)],[parent,first,second])
  self.assertEqual(self.producer.managedSelection(),1)

 def test_cancel_after_posting_an_accepted_nested_load_never_saves_unrestored_child(self):
  parent,first=self.atomic()
  self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.manualSave(1,12),1)
  self.producer.background();self.pump(20)
  self.assertEqual(self.producer.fastLoad(1,12),0)
  self.assertEqual(self.words(self.producer.branch()+96)[4],7)
  proposed=self.words(self.producer.request())[5]
  self.producer.cancel()
  self.background_enabled=True;self.pump(75)
  self.assertTrue(self.file(parent));self.assertTrue(self.file(first))
  self.assertIsNone(self.file(proposed))
  self.assertEqual(self.producer.managedSelection(),0)
  self.assertEqual([self.producer.ready(i) for i in range(2)],[1,1])

 def test_parked_parent_close_error_keeps_its_file_and_blocks_child_publication(self):
  parent,first,second=self.nested_pinned_load(1)
  self.pump(5)
  self.arm.failures(0xffffffff,1,0)
  self.background_enabled=True;self.pump(40)
  self.assertTrue(self.arm.previousDiagnostic(2))
  self.assertTrue(self.file(parent,'part'))
  self.assertIsNone(self.branch_parent(first));self.assertIsNone(self.branch_parent(second))
  self.assertEqual(self.producer.managedSelection(),0)
  self.assertEqual([self.producer.ready(i) for i in range(2)],[1,1])
  self.assertEqual(self.arm.guards(),1)

 def test_finished_child_warps_then_remains_saveable_after_durable_map(self):
  parent,child=self.atomic();self.assertEqual(self.producer.record(11,44,300),1)
  self.assertEqual(self.producer.manualSave(1,12),1)
  self.assertEqual(self.producer.recording(),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame()
  self.assertEqual(self.producer.start(),0);self.producer.stop();self.assertEqual(self.producer.record(12,48,999),0)
  self.complete();self.assertEqual(self.producer.ownsManagedSession(),1);self.assertEqual(self.producer.managedSelection(),1)
  manifest=C.create_string_buffer(256);self.assertEqual(self.producer.exportForSave(manifest),1)
  token=self.producer.selectedToken();self.assertTrue(token);self.assertEqual(self.producer.saveStarted(token),1);self.producer.saveCompleted()
  self.assertTrue(self.file(parent));self.assertTrue(self.file(child));self.assertEqual(self.arm.guards(),1)
 def fail_writer_before_checkpoint(self):
  self.atomic()
  self.background_enabled=True
  for _ in range(100):
   if not self.producer.publicationPending():break
   self.pump()
  self.assertEqual(self.producer.publicationPending(),0)
  self.assertEqual(self.producer.record(11,44,300),1)
  original=C.string_at(self.producer.snapshot(0),96)
  self.producer.sealPendingBlock()
  self.arm.failures(0,0,0)
  self.arm.requests(self.producer.request(),self.producer.branch())
  for i in range(2):self.arm.rawChunk(i,self.producer.chunk(i),self.producer.buffer(i))
  self.arm.run(2)
  result=self.response()
  self.assertEqual(result[4:6],(6,2))
  self.producer.receipts(self.arm.response(),self.arm.fence(),self.arm.branchResponse())
  return original
 def test_writer_error_after_committed_load_does_not_abort_manual_second_save(self):
  for already_polled in (False, True):
   with self.subTest(already_polled=already_polled):
    self.setUp()
    original=self.fail_writer_before_checkpoint()
    if already_polled:self.producer.serviceOnly()
    self.assertEqual(self.producer.manualSave(1,12),2)
    self.assertEqual(C.string_at(self.producer.snapshot(0),96),original)
    self.assertEqual(self.producer.ready(0),1)
    self.assertEqual(self.producer.recording(),0)
    self.assertEqual(self.arm.guards(),1)
 def test_writer_error_still_refuses_strict_checkpoint(self):
  original=self.fail_writer_before_checkpoint()
  self.assertEqual(self.producer.strictCheckpoint(),0)
  self.assertEqual(C.string_at(self.producer.snapshot(0),96),original)
  self.assertEqual(self.producer.ready(0),1)
 def wait_for_recorded_load(self, slot, generation):
  for _ in range(100):
   result=self.producer.fastLoad(slot,generation)
   if result:
    self.assertEqual(result,1)
    self.assertEqual(self.producer.commit(),1)
    self.assertEqual(self.producer.loadRecorded(),1)
    return
   self.pump()
  self.fail('recorded load did not settle')

 def test_pending_fence_gets_atomic_child_without_waiting_for_map(self):
  old=self.producer.run();reserved=self.producer.reserved()
  self.assertEqual(self.arm.prepareRun(),reserved)
  self.assertEqual(self.producer.record(20,80,101),1)
  self.assertEqual(self.producer.save(1,12),1)
  self.assertEqual(self.producer.ready(1),0)
  self.assertEqual(self.producer.fastLoad(1,12),0)
  self.assertEqual(self.producer.phase(),0)
  self.assertEqual(self.producer.fastLoadReady(1,12),0)
  self.background_enabled=False
  self.wait_for_recorded_load(1,12)
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual(self.producer.run(),reserved)
  self.assertEqual(self.producer.record(21,84,303),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame()
  self.complete()
  self.assertTrue(self.file(old));self.assertTrue(self.file(reserved))
  manifest=C.create_string_buffer(256);self.assertEqual(self.producer.exportForSave(manifest),1)
  self.assertEqual(self.arm.guards(),1)

 def test_large_unrelated_writer_is_parked_before_state_restore(self):
  parent=self.producer.run();self.producer.abandon();self.pump(30)
  self.assertEqual(self.producer.start(),1);self.pump(4);self.producer.enter();self.pump(16)
  old=self.producer.run();child=self.producer.reserved()
  self.arm.clusterBytes(512)
  self.assertEqual(self.producer.bulk(20,5000),1);self.producer.background();self.pump(25)
  self.assertGreater(len(self.file(old,'part')),32*512)
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.words(self.producer.request())[4],8)
  self.pump(1)
  self.assertEqual(self.producer.run(),child)
  self.assertEqual(self.producer.untracked(),0)
  self.assertEqual(self.producer.fastLoad(0,11),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertTrue(self.file(old,'part'))
  self.assertEqual(self.producer.record(11,44,500),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame()
  self.complete()
  self.pump(60)
  self.assertTrue(self.file(parent));self.assertTrue(self.file(child))
  self.assertIsNone(self.file(old,'part'));self.assertIsNone(self.file(old,'trim'))
  self.assertEqual(self.arm.guards(),1)

 def test_cold_child_after_restart_uses_foreground_prepare(self):
  old=self.producer.run()
  self.producer.abandon();self.pump(25)
  self.background_enabled=False
  self.assertEqual(self.producer.start(),1);self.pump(4);self.producer.enter();self.pump(4)
  current=self.producer.run()
  self.assertNotEqual(current,old)
  self.assertNotEqual(self.arm.preparePhase(),6)
  self.wait_for_recorded_load(0,11)
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual(self.producer.loadRecorded(),1)
  self.assertEqual(self.producer.record(11,44,500),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
  self.assertTrue(self.file(old));self.assertTrue(self.file(self.producer.run()))

 def test_repeated_load_after_chunk_was_submitted_replays_only_the_new_tail(self):
  parent,child=self.atomic()
  self.assertEqual(self.producer.bulk(11,5000),1);self.producer.background();self.pump(25)
  at=self.response();self.assertGreater(at[6],0)
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.words(self.producer.request())[4],9)
  self.pump(1)
  self.assertEqual(self.producer.fastLoad(0,11),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.run(),child)
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual(len(self.file(child,'part')),at[7])
  self.assertEqual(self.producer.record(11,44,789),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
  tail=self.file(child)
  self.assertTrue(self.file(parent));self.assertEqual(struct.unpack_from('>2I',tail,64),(child,1))
  self.assertEqual(struct.unpack_from('>4I',tail,len(tail)-32),(0x444f4e45,child,1,len(tail)-32))
  self.assertLess(len(tail),at[7]);self.assertEqual(self.arm.guards(),1)

 def test_rewind_preserves_recording_with_a_submitted_and_a_private_bank(self):
  parent,child=self.atomic()
  self.pump(5)  # Complete the child's open before submitting its first chunk.
  self.assertEqual(self.producer.bulk(11,4000),1);self.producer.background()
  first=self.producer.bankSubmission(0)
  self.assertGreater(first,self.response()[6]);self.assertEqual(self.producer.activeBuffer(),1)
  self.assertEqual(self.producer.bulk(4011,500),1)
  self.assertGreater(self.producer.queued(1),0);self.assertEqual(self.producer.bankSubmission(1),0)
  posted=C.string_at(self.producer.buffer(0),self.producer.queued(0))
  descriptor=C.string_at(self.producer.chunk(0),32)
  previous=self.response()
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.words(self.producer.request())[4:6],(9,child))

  self.assertEqual(self.producer.restoreRam(0,11),1)
  self.assertEqual(self.producer.bufferedRam(),1)
  self.assertEqual(self.producer.record(11,44,0x107e01),1)
  self.assertEqual(self.response(),previous)
  self.assertEqual(C.string_at(self.producer.chunk(0),32),descriptor)
  self.assertEqual(C.string_at(self.producer.buffer(0),len(posted)),posted)

  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
  tail=self.file(child)
  self.assertTrue(tail);self.assertTrue(self.file(parent));self.assertTrue(self.producer.ready(0))
  self.assertEqual(self.branch_parent(child),parent)
  records=producer.NativeProducerTests.records(self,tail)
  self.assertEqual(sum(k==27 for k,_,_,_ in records),1)
  self.assertEqual([(f,t,struct.unpack_from('>I',p)[0]) for k,f,t,p in records if k==2],[(11,44,0x107e01)])
  self.assertEqual(self.arm.guards(),1)

 def test_retarget_preserves_recording_with_a_submitted_and_a_private_bank(self):
  self.assertEqual(self.producer.record(20,80,202),1)
  self.assertEqual(self.producer.manualSave(1,12),1);self.pump(12)
  self.assertEqual(self.producer.ready(1),1)
  parent,child=self.atomic()
  self.pump(5)
  self.assertEqual(self.producer.bulk(21,4000),1);self.producer.background()
  self.assertEqual(self.producer.bulk(4021,500),1)
  self.assertEqual([self.producer.bankSubmission(i) for i in range(2)],[1,0])
  posted=C.string_at(self.producer.buffer(0),self.producer.queued(0))
  self.assertEqual(self.producer.fastLoad(1,12),0)
  self.assertEqual(self.words(self.producer.request())[4:6],(10,child))

  self.assertEqual(self.producer.restoreRam(1,12),1)
  self.assertEqual(self.producer.bufferedRam(),1)
  self.assertEqual(C.string_at(self.producer.buffer(0),len(posted)),posted)
  self.assertEqual(self.producer.record(21,84,0x238f01),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
  tail=self.file(child)
  prefix=struct.unpack_from('<8I',C.string_at(self.producer.snapshot(1)+8,32))
  self.assertEqual(struct.unpack_from('>3I',tail,48),(0x12345678,parent,prefix[5]))
  records=producer.NativeProducerTests.records(self,tail)
  self.assertEqual([(f,t,struct.unpack_from('>4I',p,12)) for k,f,t,p in records if k==27],
                   [(prefix[3],prefix[4],(prefix[0],prefix[1],prefix[5],prefix[7]))])
  self.assertEqual([(f,t,struct.unpack_from('>I',p)[0]) for k,f,t,p in records if k==2],[(21,84,0x238f01)])
  self.assertTrue(self.producer.ready(0));self.assertTrue(self.producer.ready(1))
  self.assertEqual(self.arm.guards(),1)

 def test_rewind_reclaims_an_acknowledged_bank_but_never_an_outstanding_bank(self):
  for acknowledge in (False, True):
   with self.subTest(acknowledge=acknowledge):
    self.setUp()
    parent,child=self.atomic()
    self.pump(5)
    self.assertEqual(self.producer.bulk(11,4000),1);self.producer.background()
    self.assertEqual(self.producer.bulk(4011,3000),1);self.producer.sealPendingBlock()
    self.assertEqual([self.producer.bankSubmission(i) for i in range(2)],[1,2])
    self.assertEqual(self.response()[6],0)
    descriptors=[C.string_at(self.producer.chunk(i),32) for i in range(2)]
    posted=[C.string_at(self.producer.buffer(i),self.producer.queued(i)) for i in range(2)]

    if acknowledge:
     self.arm.requests(self.producer.request(),self.producer.branch())
     for i in range(2):self.arm.rawChunk(i,self.producer.chunk(i),self.producer.buffer(i))
     for _ in range(30):
      self.arm.run(1)
      if self.response()[6]:break
     self.assertEqual(self.response()[6],1)
     # Hand the receipt to PPC without running its regular bank reclamation.
     self.producer.receipts(self.arm.response(),self.arm.fence(),self.arm.branchResponse())
     self.assertEqual(self.producer.bankSubmission(0),1)

    self.assertEqual(self.producer.fastLoad(0,11),0)
    self.assertEqual(self.words(self.producer.request())[4:6],(9,child))
    self.assertEqual(self.producer.restoreRam(0,11),int(acknowledge))
    self.assertEqual([C.string_at(self.producer.chunk(i),32) for i in range(2)],descriptors)
    for i in range(int(acknowledge),2):
     self.assertEqual(C.string_at(self.producer.buffer(i),len(posted[i])),posted[i])
    if acknowledge:
     self.assertEqual(self.producer.record(11,44,0x19ec21),1)
     self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
     tail=self.file(child)
     self.assertTrue(tail);self.assertEqual(self.branch_parent(child),parent)
     rows=producer.NativeProducerTests.records(self,tail)
     self.assertEqual(sum(k==27 for k,_,_,_ in rows),1)
     self.assertEqual([(f,t,struct.unpack_from('>I',p)[0]) for k,f,t,p in rows if k==2],[(11,44,0x19ec21)])
    else:
     self.background_enabled=True;self.pump(100)
     self.assertFalse(self.file(child))
    self.assertTrue(self.file(parent));self.assertTrue(self.producer.ready(0))
    self.assertEqual(self.arm.guards(),1)

 def retarget_submitted_child(self):
  self.assertEqual(self.producer.record(20,80,202),1)
  self.assertEqual(self.producer.manualSave(1,12),1);self.pump(12)
  self.assertEqual(self.producer.ready(1),1)
  parent,child=self.atomic()
  self.assertEqual(self.producer.bulk(25,3100),1);self.producer.background();self.pump(25)
  self.assertGreater(self.response()[6],0);self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual(self.producer.fastLoad(1,12),0)
  self.assertEqual(self.words(self.producer.request())[4:6],(10,child))
  self.assertEqual(self.words(self.producer.branch()+96)[4],6)
  self.assertEqual(self.producer.fastLoadReady(1,12),0)
  return parent,child

 def test_alternate_slot_sees_map_published_since_the_last_game_tick(self):
  self.assertEqual(self.producer.record(20,80,202),1)
  self.assertEqual(self.producer.manualSave(1,12),1);self.pump(12)
  self.assertEqual(self.producer.ready(1),1)
  parent,first=self.atomic()
  self.assertEqual(self.producer.record(11,44,0x67),1)
  self.background_enabled=True
  for _ in range(80):
   self.pump()
   if self.arm.fastDiagnostic(1)==10:break
  self.assertEqual(self.arm.fastDiagnostic(1),10)
  self.producer.grantPreparation()
  self.arm.prepareInputs(self.producer.prepareRequest(),self.producer.preparePermit())
  self.arm.backgroundWarm()
  self.producer.receipts(self.arm.response(),self.arm.fence(),self.arm.branchResponse())
  self.producer.prepareReceipt(self.arm.prepareResponse())
  self.assertEqual(self.branch_parent(first),parent)
  # The storage worker just published the map. The game's regular poll
  # has not yet observed it, and this map can no longer be retargeted.
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual(self.producer.fastLoad(1,12),0)
  self.assertEqual(self.words(self.producer.request())[4],8)
  self.assertNotEqual(self.words(self.producer.request())[5],first)
  self.assertEqual(self.producer.restoreRam(1,12),1)
  self.assertEqual(self.producer.record(21,84,0x68),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
  child=self.producer.run()
  self.assertNotEqual(child,first)
  self.assertEqual(self.branch_parent(first),parent)
  self.assertEqual(self.branch_parent(child),parent)
  expected=struct.unpack_from('<8I',C.string_at(self.producer.snapshot(1)+8,32))
  saved_edge=self.data(f'ref_12345678_{child:08X}_464F524B_00000001_00000001.msgb')
  self.assertEqual(struct.unpack_from('>8I',saved_edge,32),expected)

 def test_retarget_private_child_emits_only_the_selected_pin(self):
  parent,child=self.retarget_submitted_child()
  target=struct.unpack_from('<8I',C.string_at(self.producer.snapshot(1)+8,32))
  self.commit_retarget_without_disk_io()

  self.assertEqual((self.producer.run(),self.producer.frame(),self.producer.tick()),(child,target[3],target[4]))
  self.assertEqual(self.producer.record(21,84,777),1);self.assertEqual(self.producer.finishManaged(),1)
  self.producer.next_frame();self.complete()
  data=self.file(child)
  self.assertEqual(struct.unpack_from('>3I',data,48),(0x12345678,parent,target[5]))
  branch=self.data(f'ref_12345678_{child:08X}_464F524B_00000001_00000001.msgb')
  self.assertEqual(struct.unpack_from('>8I',branch,32),target)
  records=producer.NativeProducerTests.records(self,data)
  self.assertEqual([(f,t,struct.unpack_from('>I',p)[0]) for k,f,t,p in records if k==2],[(21,84,777)])
  self.assertEqual([(f,t,struct.unpack_from('>4I',p,12)) for k,f,t,p in records if k==27],
                   [(target[3],target[4],(target[0],target[1],target[5],target[7]))])
  self.assertEqual(struct.unpack_from('>4I',data,len(data)-32),(0x444f4e45,child,1,len(data)-32))
  self.assertEqual(self.producer.ready(0),1);self.assertEqual(self.producer.ready(1),1)

 def commit_retarget_without_disk_io(self,slot=1,generation=12):
  counts=[self.arm.retargetIo(i) for i in range(6)]
  self.pump();self.assertEqual(self.producer.fastLoad(slot,generation),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual([self.arm.retargetIo(i) for i in range(6)],counts)

 def test_alternating_before_validation_preserves_only_latest_checkpoint(self):
  parent,child=self.retarget_submitted_child()
  original=self.file(child,'part')
  self.commit_retarget_without_disk_io()
  for slot,generation in ((0,11),(1,12),(0,11)):
   self.assertEqual(self.producer.fastLoad(slot,generation),0)
   self.assertEqual(self.words(self.producer.request())[4:6],(10,child))
   self.commit_retarget_without_disk_io(slot,generation)
   self.assertEqual(self.file(child,'part'),original)
  self.assertEqual(self.producer.record(11,44,444),1);self.assertEqual(self.producer.finishManaged(),1)
  self.producer.next_frame();self.complete()
  target=struct.unpack_from('<8I',C.string_at(self.producer.snapshot(0)+8,32))
  data=self.file(child)
  self.assertEqual(struct.unpack_from('>3I',data,48),(0x12345678,parent,target[5]))
  records=producer.NativeProducerTests.records(self,data)
  self.assertEqual([(f,t,struct.unpack_from('>I',p)[0]) for k,f,t,p in records if k==2],[(11,44,444)])
  branch=self.data(f'ref_12345678_{child:08X}_464F524B_00000001_00000001.msgb')
  self.assertEqual(struct.unpack_from('>8I',branch,32),target)

 def assert_retarget_collision_preserves_original(self,temporary):
  _,child=self.retarget_submitted_child()
  original=self.file(child,'part')
  self.assertEqual(self.arm.seedRetargetCollision(temporary),1)
  self.commit_retarget_without_disk_io()
  self.assertEqual(self.file(child,'part'),original)
  self.pump()
  self.assertEqual(self.response()[4:6],(6,6))
  self.assertEqual(self.arm.fastDiagnostic(3),6)
  self.assertEqual(self.producer.managedSelection(),0)
  self.assertEqual(self.file(child,'part'),original)
  suffix='mbpt' if temporary else 'msgb'
  self.assertEqual(self.data(f'ref_12345678_{child:08X}_464F524B_00000001_00000001.{suffix}'),b'keep')
  self.pump(10)
  self.assertEqual(self.file(child,'part'),original)

 def test_existing_map_refuses_retarget(self):
  self.assert_retarget_collision_preserves_original(False)

 def test_existing_partial_map_refuses_retarget(self):
  self.assert_retarget_collision_preserves_original(True)

 def test_source_close_failure_refuses_retarget_without_altering_header(self):
  _,child=self.retarget_submitted_child()
  original=self.file(child,'part')
  self.arm.failures(0xffffffff,1,0);self.commit_retarget_without_disk_io();self.pump()
  self.assertEqual(self.response()[4:6],(6,6))
  self.assertEqual(self.arm.fastDiagnostic(3),6)
  self.assertEqual(self.producer.managedSelection(),0)
  self.assertEqual(self.file(child,'part'),original)
  self.assertIsNone(self.file(child))

 def test_partial_retarget_header_write_cannot_publish_child(self):
  _,child=self.retarget_submitted_child()
  self.arm.failures(self.arm.written()+9,0,0);self.commit_retarget_without_disk_io();self.pump()
  self.assertEqual(self.response()[4:6],(6,2))
  self.assertEqual(self.arm.fastDiagnostic(3),2)
  self.assertEqual(self.producer.managedSelection(),0)
  self.assertIsNone(self.file(child))
  self.assertIsNone(self.data(f'ref_12345678_{child:08X}_464F524B_00000001_00000001.msgb'))

 def test_large_rewind_keeps_allocation_until_the_new_fence(self):
  parent,child=self.atomic()
  self.assertEqual(self.producer.bulk(11,5000),1);self.producer.background();self.pump(25)
  self.arm.clusterBytes(512)
  old=self.file(child,'part')
  self.assertGreater(len(old),16384)
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.words(self.producer.request())[4],9)
  self.pump(1)
  self.assertEqual(self.response()[5],0)
  self.assertEqual(self.file(child,'part'),old)
  self.assertEqual(self.producer.fastLoad(0,11),1)
  self.assertEqual(self.producer.commit(),1)
  self.assertEqual(self.producer.loadRecorded(),1)
  self.assertEqual(self.producer.record(11,44,777),1)
  self.assertEqual(self.producer.manualSave(1,12),1)
  self.pump(20)
  self.assertEqual(self.producer.ready(1),1)
  self.assertLess(len(self.file(child,'part')),len(old))
  self.assertEqual(self.producer.record(12,48,99),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
  self.assertTrue(self.file(parent));self.assertTrue(self.file(self.producer.run()))
  self.assertEqual(self.arm.guards(),1)

 def test_failed_tail_cut_cannot_publish_stale_ghost(self):
  parent,child=self.atomic()
  self.assertEqual(self.producer.bulk(11,5000),1);self.producer.background();self.pump(25)
  self.assertEqual(self.producer.fastLoad(0,11),0);self.pump(1)
  self.assertEqual(self.producer.fastLoad(0,11),1);self.assertEqual(self.producer.commit(),1)
  self.arm.truncateError(1)
  self.assertEqual(self.producer.record(11,44,900),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame()
  self.background_enabled=True
  for _ in range(140):
   self.producer.next_frame();self.pump()
   if self.response()[4]==6:break
  self.assertEqual(self.response()[4:6],(6,2))
  self.assertIsNone(self.file(child));self.assertTrue(self.file(parent))
  manifest=C.create_string_buffer(256);self.assertEqual(self.producer.exportForSave(manifest),0)

 def test_loading_old_recorded_slot_with_preference_off_keeps_its_parent_and_stays_off(self):
  parent=self.producer.run();self.background_enabled=False
  try:
   self.producer.setRecordingPreference(0)
   self.assertEqual(self.producer.restoreRam(0,11),0)
   self.assertEqual(self.producer.bufferedRam(),0)
   self.assertEqual(self.producer.record(11,44,777),0)
   self.background_enabled=True;self.pump(40)
   self.assertTrue(self.file(parent));self.assertTrue(self.producer.ready(0))
   self.assertFalse(self.producer.managedSelection())
  finally:self.producer.setRecordingPreference(1)

 def test_ram_load_keeps_protected_pb_token_available_for_the_later_save_choice(self):
  self.assertEqual(self.producer.finishManaged(),1)
  pb=0x30000014;self.producer.protectManaged(pb);self.assertTrue(self.producer.pendingManagedPB(pb))
  self.assertEqual(self.producer.restoreRam(0,11),0)
  self.complete()
  self.assertTrue(self.producer.pendingManagedPB(pb));self.assertTrue(self.producer.selectManagedPB(pb))
  manifest=C.create_string_buffer(256)
  self.assertTrue(self.producer.exportForSave(manifest));self.assertEqual(self.producer.selectedToken(),pb)

 def test_loading_while_buffered_finish_is_pending_preserves_earned_result(self):
  parent=self.producer.run();self.background_enabled=False
  self.assertEqual(self.producer.fastLoad(0,11),0);self.assertEqual(self.producer.restoreRam(0,11),1)
  child=self.producer.run()
  self.assertEqual(self.producer.record(11,44,0x4455),1)
  self.assertEqual(self.producer.finishManaged(),1)
  self.assertEqual(self.producer.restoreRam(0,11),0)
  self.assertEqual(self.producer.bufferedRam(),1);self.assertEqual(self.producer.record(12,48,0x7788),0)
  self.complete()
  self.assertEqual(self.branch_parent(child),parent);self.assertTrue(self.file(child))
  self.assertTrue(self.producer.managedSelection());self.assertTrue(self.file(parent))

 def test_both_banks_owned_never_reuse_their_data_or_lose_a_pinned_parent(self):
  parent=self.producer.run();self.background_enabled=False
  self.assertEqual(self.producer.bulk(11,7000),1);self.producer.background()
  self.assertEqual(self.producer.bulk(7011,7000),1);self.producer.sealPendingBlock()
  self.assertTrue(all(self.producer.bankSubmission(i) for i in range(2)))
  used=[self.producer.queued(i) for i in range(2)];self.assertTrue(all(used))
  original=[C.string_at(self.producer.buffer(i),used[i]) for i in range(2)]
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.producer.restoreRam(0,11),0)
  self.assertEqual(self.producer.bufferedRam(),0)
  self.assertEqual(original,[C.string_at(self.producer.buffer(i),used[i]) for i in range(2)])
  self.assertFalse(self.producer.record(11,44,888))
  self.background_enabled=True;self.pump(100)
  self.assertTrue(self.file(parent));self.assertEqual(self.producer.ready(0),1)
  self.assertEqual(self.arm.guards(),1)

 def test_stalled_storage_after_warp_and_finalizing_previous_take(self):
  parent=self.producer.run();self.producer.abandon();self.pump(30)
  self.assertEqual(self.producer.start(),1);self.pump(4);self.producer.enter();self.pump(10)
  self.assertNotEqual(self.producer.run(),parent)
  self.background_enabled=False
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.producer.restoreRam(0,11),1);self.assertEqual(self.producer.bufferedRam(),1)
  self.assertEqual(self.producer.record(11,44,700),1)
  self.pump(30);self.assertEqual(self.producer.bufferedRam(),0)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame()
  self.assertEqual(self.producer.restoreRam(0,11),0)
  self.complete()
  self.assertTrue(self.file(parent));self.assertTrue(self.producer.managedSelection())

 def test_warp_during_private_capture_does_not_mix_the_unrelated_stage(self):
  parent=self.producer.run();self.background_enabled=False
  self.assertEqual(self.producer.fastLoad(0,11),0);self.assertEqual(self.producer.restoreRam(0,11),1)
  child=self.producer.run();self.assertEqual(self.producer.record(11,44,0x7777),1)
  self.assertEqual(self.producer.start(),0)
  self.assertEqual(self.producer.record(12,48,0x8888),0)
  self.background_enabled=True;self.pump(80)
  self.assertTrue(self.file(parent));self.assertIsNone(self.file(child));self.assertFalse(self.producer.managedSelection())

 def test_unserviced_writer_overflow_keeps_the_parent_and_refuses_publication(self):
  parent=self.producer.run();self.background_enabled=False
  self.assertEqual(self.producer.fastLoad(0,11),0);self.assertEqual(self.producer.restoreRam(0,11),1)
  child=self.producer.run()
  self.assertEqual(self.producer.bulk(11,15000),0)
  self.producer.step();self.assertFalse(self.producer.bufferedRam())
  self.assertFalse(self.producer.record(18001,72004,700))
  self.background_enabled=True;self.pump(80)
  self.assertFalse(self.file(child));self.assertFalse(self.producer.managedSelection())
  self.assertTrue(self.file(parent));self.assertTrue(self.producer.ready(0));self.assertEqual(self.arm.guards(),1)

 def test_unserviced_writer_uses_free_bank_and_saves_only_final_restored_suffix(self):
  parent=self.producer.run();self.background_enabled=False
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.producer.restoreRam(0,11),1);self.assertEqual(self.producer.bufferedRam(),1)
  child=self.producer.run();self.assertNotEqual(child,parent)
  self.assertEqual(self.producer.record(11,44,0x12ab77),1)
  self.producer.step()
  self.assertEqual(self.producer.bufferedRam(),1)
  self.assertEqual(self.producer.restoreRam(0,11),1)
  self.assertEqual(self.producer.record(11,44,0x9a7c01),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame()
  self.complete()
  self.assertEqual(self.producer.bufferedRam(),0)
  self.assertEqual(self.branch_parent(child),parent)
  import io
  from pathlib import Path
  import sys
  sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools/ghost_trace"))
  try:from inspect_trace import chunk_payload
  finally:sys.path.pop(0)
  data=self.file(child);self.assertTrue(data)
  stream=io.BytesIO(data);stream.seek(64);rows=[]
  while stream.tell()<len(data)-32:
   chunk=struct.unpack(">8I",stream.read(32));payload=chunk_payload(stream,chunk,3)
   off=0
   while off<len(payload):
    kind,size,frame,tick=struct.unpack_from(">HHII",payload,off)
    rows.append((kind,frame,tick,payload[off+12:off+12+size]));off+=12+size
  self.assertEqual(sum(row[0]==27 for row in rows),1)
  self.assertEqual([struct.unpack_from(">I",row[3])[0] for row in rows if row[0]==2],[0x9a7c01])
  self.assertTrue(self.file(parent));self.assertTrue(self.producer.managedSelection())

 def test_load_published_run_checkpoint_with_new_draft_keeps_original_and_branch(self):
  parent=self.producer.run()
  self.assertEqual(self.producer.record(11,44,402),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
  manifest=C.create_string_buffer(256);self.assertEqual(self.producer.exportForSave(manifest),1)
  published=self.producer.selectedToken();self.assertTrue(published)
  self.assertEqual(self.producer.saveStarted(published),1);self.producer.saveCompleted()
  original=self.file(parent);self.assertTrue(original)
  self.background_enabled=False
  self.assertEqual(self.producer.fastLoad(0,11),0)
  self.assertEqual(self.words(self.producer.request())[4],8)
  self.pump(1);self.assertEqual(self.producer.fastLoad(0,11),1)
  self.assertEqual(self.producer.commit(),1);self.assertEqual(self.producer.loadRecorded(),1)
  child=self.producer.run();self.assertNotEqual(child,parent)
  self.assertEqual(self.producer.publicationPending(),1)
  self.assertEqual(self.producer.record(11,44,12345),1)
  self.assertEqual(self.producer.finishManaged(),1);self.producer.next_frame();self.complete()
  self.assertEqual(self.file(parent),original)
  data=self.file(child);self.assertTrue(data)
  self.assertEqual(struct.unpack_from('>3I',data,48),(0x12345678,parent,1))
  self.assertTrue(self.data(f'ref_12345678_{child:08X}_464F524B_00000001_00000001.msgb'))
  self.assertTrue(self.producer.exportForSave(manifest));self.assertNotEqual(self.producer.selectedToken(),published)
  self.assertEqual(self.arm.guards(),1)

 def test_actual_atomic_older_parent_retires_unrelated_current(self):
  parent=self.producer.run();self.producer.abandon();self.pump(30)
  self.assertEqual(self.producer.start(),1);self.pump(4);self.producer.enter();self.pump(16)
  old=self.producer.run();self.assertNotEqual(old,parent);self.assertEqual(self.producer.record(12,48,500),1)
  abandoned,child=self.atomic();self.assertEqual(abandoned,old)
  self.assertEqual(self.producer.record(11,44,300),1);self.assertEqual(self.producer.finishManaged(),1)
  self.complete();self.assertIsNone(self.file(old,'part'));self.assertTrue(self.file(parent));self.assertTrue(self.file(child))

if __name__=='__main__':unittest.main()
