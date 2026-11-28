#include "susamune/ghost_world_witness.h"
#if defined(__powerpc__)
#include "SMS/Enemy/Conductor.hxx"
#include "SMS/Enemy/HamuKuri.hxx"
#include "susamune/addresses.hxx"
static_assert(__builtin_offsetof(TConductor,_10)==0x10&&__builtin_offsetof(TConductor,_20)==0x20&&
    __builtin_offsetof(TConductor,_30)==0x30&&sizeof(JGadget::TList<TLiveActor*>)==16,"conductor roster layout");
static_assert(__builtin_offsetof(TLiveManager,mMaxObjs)==0x10&&__builtin_offsetof(TLiveManager,mObjCount)==0x14&&
    __builtin_offsetof(TLiveManager,mObjAry)==0x18,"live manager array layout");
static_assert(__builtin_offsetof(TLiveActor,mKeyCode)==8&&__builtin_offsetof(TLiveActor,mTranslation)==0x10&&
    __builtin_offsetof(TLiveActor,mScale)==0x24&&__builtin_offsetof(TLiveActor,mRotation)==0x30&&
    __builtin_offsetof(TLiveActor,mObjectID)==0x4c&&__builtin_offsetof(TLiveActor,mObjectType)==0x64&&
    __builtin_offsetof(TLiveActor,mPositionalVelocity)==0x94&&__builtin_offsetof(TLiveActor,mRotationalVelocity)==0xa0&&
    __builtin_offsetof(TLiveActor,mSpeed)==0xac&&__builtin_offsetof(TLiveActor,mStateFlags)==0xf0,"audited live actor fields");
#endif
namespace GhostWorldWitness {
namespace {
unsigned word(const unsigned char *p) { return unsigned(p[0])<<24|unsigned(p[1])<<16|unsigned(p[2])<<8|p[3]; }
void put(unsigned char *p,unsigned value) { p[0]=value>>24;p[1]=value>>16;p[2]=value>>8;p[3]=value; }
unsigned hashWord(unsigned hash,unsigned value) {
    constexpr unsigned prime=16777619u;
    hash=(hash^(value>>24))*prime;
    hash=(hash^((value>>16)&255u))*prime;
    hash=(hash^((value>>8)&255u))*prime;
    return (hash^(value&255u))*prime;
}
bool fail(Hash &h,Status status) { if(!h.status)h.status=status;return false; }
bool address(unsigned p,unsigned bytes) { return !(p&3u)&&p>=0x80003100u&&bytes<=0x1800000u&&p<=0x81800000u-bytes; }
bool read(const Memory &m,unsigned p,void *out,unsigned bytes) { return address(p,bytes)&&m.read(m.context,p,out,bytes); }
unsigned actorSlot(const Hash &h,unsigned identity) {
    const unsigned mask=h.slots-1;
    unsigned slot=(identity>>4)&mask;
    for(unsigned i=0;i<h.slots;++i,slot=(slot+1)&mask)
        if(!h.seen[slot]||h.seen[slot]==identity)return slot;
    return h.slots;
}
bool countReference(Hash &h) {
    return ++h.references<=kMaxReferences||fail(h,CAPACITY);
}
bool insertActor(Hash &h,unsigned slot,unsigned identity,const Actor &a) {
    if(slot==h.slots||h.count==kMaxActors)return fail(h,CAPACITY);
    unsigned hash=hashWord(h.value,h.count+1);
    hash=hashWord(hashWord(hash,a.nameKey),a.type);
    for(unsigned scalar:a.scalar) {
        if((scalar&0x7f800000u)==0x7f800000u)return fail(h,NONFINITE);
        hash=hashWord(hash,(scalar&0x7fffffffu)?scalar:0);
    }
    h.seen[slot]=identity;
    ++h.count;
    h.value=hashWord(hashWord(hash,a.hitFlags),a.liveFlags);
    return true;
}
unsigned actorWord(unsigned raw) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(raw);
#else
    return raw;
#endif
}
bool actor(const Memory &m,Hash &h,unsigned p) {
    // A diagnostic snapshot reads each actor once, even if two managers own it.
    if(!address(p,0xf4))return fail(h,BAD_SOURCE);
    const unsigned slot=actorSlot(h,p);
    if(slot<h.slots&&h.seen[slot])return countReference(h);
    // The actor prefix and all sampled scalar offsets are word-aligned.
    unsigned raw[0xf4 / sizeof(unsigned)];
    if (!read(m, p, raw, sizeof(raw))) return fail(h, BAD_SOURCE);
    Actor a;
    a.nameKey = actorWord(raw[8 / 4]) >> 16;
    a.type = actorWord(raw[0x4c / 4]);
    static const unsigned char offsets[] = {0x10 / 4, 0x30 / 4, 0x24 / 4, 0x94 / 4, 0xa0 / 4, 0xac / 4};
    for (unsigned group = 0; group < 6; ++group)
        for (unsigned axis = 0; axis < 3; ++axis)
            a.scalar[group * 3 + axis] = actorWord(raw[offsets[group] + axis]);
    a.hitFlags = actorWord(raw[0x64 / 4]);
    a.liveFlags = actorWord(raw[0xf0 / 4]);
    return countReference(h)&&insertActor(h,slot,p,a);
}
bool list(const Memory &m,Hash &h,unsigned p,bool managers,unsigned &managerCount) {
    unsigned char bytes[16];
    if(!read(m,p,bytes,16))return fail(h,BAD_SOURCE);
    const unsigned count=word(bytes+4),end=p+8,last=word(bytes+12);
    unsigned node=word(bytes+8),previous=end;
    if(count>(managers?kMaxManagers:kMaxActors))return fail(h,CAPACITY);
    for(unsigned i=0;i<count;++i) {
        if(node==end||!read(m,node,bytes,12))return fail(h,BAD_ROSTER);
        const unsigned next=word(bytes),back=word(bytes+4),item=word(bytes+8);
        if(back!=previous)return fail(h,BAD_ROSTER);
        if(managers) {
            if(++managerCount>kMaxManagers)return fail(h,CAPACITY);
            if(!address(item,0x38)||!read(m,item+0x10,bytes,12))return fail(h,BAD_SOURCE);
            const unsigned capacity=word(bytes),actors=word(bytes+4),array=word(bytes+8);
            if(actors>capacity||capacity>2048)return fail(h,BAD_ROSTER);
            if(actors&&!address(array,actors*4))return fail(h,BAD_SOURCE);
            for(unsigned n=0;n<actors;++n) {
                if(!read(m,array+n*4,bytes,4))return fail(h,BAD_SOURCE);
                if(!actor(m,h,word(bytes)))return false;
            }
        } else if(!actor(m,h,item))return false;
        previous=node;node=next;
    }
    return (node==end&&previous==last)||fail(h,BAD_ROSTER);
}
}
bool begin(Hash &h,unsigned *scratch,unsigned slots) {
    h={};h.seen=scratch;h.slots=slots;
    const auto p=reinterpret_cast<__UINTPTR_TYPE__>(scratch),q=reinterpret_cast<__UINTPTR_TYPE__>(&h);
    if(!scratch||!slots||slots>4096||(slots&(slots-1))||(p&3u)||p+slots*4u<p||
       (p<q+sizeof(h)&&q<p+slots*4u))return fail(h,ARGUMENT);
    for(unsigned i=0;i<slots;++i)scratch[i]=0;
    h.value=hashWord(hashWord(2166136261u,0x57574e31u),kScope);return true;
}
bool add(Hash &h,unsigned identity,const Actor &a) {
    if(h.status)return false;
    if(!address(identity,0xf4)||a.nameKey>0xffffu)return fail(h,ARGUMENT);
    if(!countReference(h))return false;
    const unsigned slot=actorSlot(h,identity);
    return (slot<h.slots&&h.seen[slot])||insertActor(h,slot,identity,a);
}
Record finish(const Hash &h) { return {kScope,h.status,h.status?0u:h.count,h.status?0u:hashWord(h.value,h.count)}; }
Record capture(const Memory &m,unsigned conductor,unsigned *scratch,unsigned slots) {
    Hash h;if(!begin(h,scratch,slots))return finish(h);
    if(!m.read||!address(conductor,0x40)){fail(h,BAD_SOURCE);return finish(h);}
    unsigned managers=0;
    if(list(m,h,conductor+0x20,true,managers)&&list(m,h,conductor+0x10,true,managers))
        list(m,h,conductor+0x30,false,managers);
    return finish(h);
}
namespace {
struct Snapshot {Memory memory;unsigned char *rows;unsigned capacity,count;};
bool snapshotRead(void *raw,unsigned address,void *out,unsigned bytes) {
    Snapshot &s=*static_cast<Snapshot*>(raw);
    if(!s.memory.read(s.memory.context,address,out,bytes))return false;
    if(bytes==0xf4) {
        if(s.count==s.capacity)return false;
        unsigned char *row=s.rows+s.count*256;
        put(row,address);put(row+4,s.count);__builtin_memcpy(row+8,out,0xf4);put(row+252,0);++s.count;
    }
    return true;
}
}
Record captureSnapshot(const Memory &memory,unsigned conductor,unsigned *scratch,unsigned slots,
                       unsigned char *rows,unsigned capacity,unsigned &count) {
    count=0;
    if(!memory.read||!rows||!capacity||capacity>kMaxActors)return {kScope,ARGUMENT,0,0};
    Snapshot snapshot={memory,rows,capacity,0};
    const Record result=capture({&snapshot,snapshotRead},conductor,scratch,slots);
    count=snapshot.count;return result;
}
void encode(unsigned char (&wire)[kWireBytes],const Record &r) {
    put(wire,kSchema);put(wire+4,r.scope);put(wire+8,r.status);put(wire+12,r.count);put(wire+16,r.hash);
}
bool decode(const void *data,unsigned bytes,Record &out) {
    if(!data||bytes!=kWireBytes)return false;
    const auto *p=static_cast<const unsigned char*>(data);
    const Record r={word(p+4),word(p+8),word(p+12),word(p+16)};
    if(word(p)!=kSchema||r.scope!=kScope||r.status>ARGUMENT||r.count>kMaxActors||
       (r.status&&(r.count||r.hash)))return false;
    out=r;return true;
}
bool matches(const Record &a,const Record &b) {
    return a.status==COMPLETE&&b.status==COMPLETE&&a.scope==kScope&&b.scope==a.scope&&a.count==b.count&&a.hash==b.hash;
}
#if defined(__powerpc__)
namespace {
bool nativeRead(void *,unsigned p,void *out,unsigned bytes) {
    __builtin_memcpy(out,reinterpret_cast<const void*>(p),bytes);return true;
}
constexpr unsigned kFireStuVtable=SUSAMUNE_MEM1_ADDR(0x803d47c4u,0x803aff7cu,0x803a8264u);
static_assert(__builtin_offsetof(THamuKuri,_1A8)==0x1a8,"Fire Stu walking animation counter");
struct PinnaFireRoster {
    THamuKuri *actors[MS_TRACE_PINNA_FIRE_LIMIT];
    unsigned count;
};
bool readPinnaFireActor(void *context,unsigned p,void *out,unsigned bytes) {
    nativeRead(nullptr,p,out,bytes);
    const auto *data=static_cast<const unsigned char*>(out);
    if(bytes!=0xf4||word(data)!=kFireStuVtable||word(data+0x4c)!=0x10000011u)return true;
    auto &roster=*static_cast<PinnaFireRoster*>(context);
    if(roster.count==MS_TRACE_PINNA_FIRE_LIMIT||!address(p,0x1ac))return false;
    roster.actors[roster.count++]=reinterpret_cast<THamuKuri*>(p);
    return true;
}
bool readPinnaFireRoster(PinnaFireRoster &roster,unsigned conductor,unsigned *scratch,unsigned slots) {
    return capture({&roster,readPinnaFireActor},conductor,scratch,slots).status==COMPLETE&&roster.count;
}
}
Record captureNative(unsigned conductor,unsigned *scratch,unsigned slots) {
    return capture({nullptr,nativeRead},conductor,scratch,slots);
}
bool capturePinnaFireStartup(unsigned conductor,unsigned *scratch,unsigned slots,PinnaFireStartup &state) {
    PinnaFireRoster roster={};
    if(!readPinnaFireRoster(roster,conductor,scratch,slots))return false;
    state.count=roster.count;
    for(unsigned i=0;i<roster.count;++i) {
        const auto *actor=roster.actors[i];
        state.actors[i]={actor->mKeyCode,actor->_1A8};
    }
    return true;
}
bool restorePinnaFireStartup(unsigned conductor,unsigned *scratch,unsigned slots,const PinnaFireStartup &state) {
    PinnaFireRoster roster={};
    if(!readPinnaFireRoster(roster,conductor,scratch,slots)||roster.count!=state.count)return false;
    for(unsigned i=0;i<roster.count;++i)if(roster.actors[i]->mKeyCode!=state.actors[i].key)return false;
    for(unsigned i=0;i<roster.count;++i)roster.actors[i]->_1A8=state.actors[i].counter;
    return true;
}
Record snapshotNative(unsigned conductor,unsigned *scratch,unsigned slots,unsigned char *rows,unsigned capacity,unsigned &count) {
    return captureSnapshot({nullptr,nativeRead},conductor,scratch,slots,rows,capacity,count);
}
#endif
}
