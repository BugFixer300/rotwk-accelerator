import sys
m=open('../../src/aotr_merge.inc').read(); p=open('../../src/aotr_meshpart.inc').read()
def cut(s,a,b): i=s.index(a); return s[i:s.index(b,i)]
open('s.inc','w').write(cut(m,'struct MgFx {','// why a skinned mesh')+cut(p,'#define MP_HOLD_DIFF','#define MP_SITE_A')+'#define MP_HASH 65536\n'+cut(p,'struct MpEnt','static volatile LONG g_mpOn')+cut(p,'static bool mpHold','static char __cdecl mpCall3'))
