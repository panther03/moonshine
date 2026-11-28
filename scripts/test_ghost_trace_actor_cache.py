"""Exercise recorder actor keys with stale payload bytes after a RAM restore."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_ghost_tas_clock import function

ROOT = Path(__file__).resolve().parents[1]


class ActorCacheTests(unittest.TestCase):
    def test_restore_then_full_record_and_delta(self):
        source = (ROOT / "src/ghost_trace.cpp").read_text()
        actor_types = source[source.index("struct Actor {"):source.index("static_assert(sizeof(State)")]
        emit = function(source, "void actor(").replace(
            "reinterpret_cast<unsigned>(p)", "unsigned(reinterpret_cast<uintptr_t>(p))")
        fixture = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include "susamune/ghost_trace.h"
struct {unsigned frame, actorSerial, actorCount, worldHash;} s;
static unsigned size, flags, identity, mask, writes;
static bool readable(const void*, unsigned){return true;}
static void stop(unsigned){assert(false);}
static unsigned word(const unsigned char *p){return p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3];}
static void append(unsigned kind,const unsigned char *data,unsigned bytes){
    assert(kind == MS_TRACE_ACTOR);
    identity=word(data);flags=word(data+12);mask=word(data+16);size=bytes;++writes;
}
'''
        exercise = r'''
static ActorKeys actorKeys;
static Actor actors[1024];
EMIT
int main(){
    alignas(32) static unsigned input[84];
    memset(actors,0xa7,sizeof(actors));
    s.frame=1; actor(input,sizeof(input));
    assert(writes==1 && flags==1 && identity==1 && size==28+sizeof(input) && mask==~0u);
    ++s.frame; actor(input,sizeof(input));assert(writes==1);
    input[1]=99; ++s.frame;actor(input,sizeof(input));
    assert(writes==2 && !flags && identity==1 && size==32 && mask==2);
    memset(actorKeys,0,sizeof(actorKeys));
    ++s.frame; actor(input,sizeof(input));
    assert(writes==3 && flags==1 && identity==2 && size==28+sizeof(input) && mask==~0u);
}
'''.replace("EMIT", emit)
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            cpp, exe = folder / "actors.cpp", folder / "actors.exe"
            cpp.write_text(fixture + actor_types + exercise)
            subprocess.run(["C:/msys64/mingw64/bin/g++.exe", "-std=c++11", "-O2",
                            "-static", "-I", str(ROOT/"include"), str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
