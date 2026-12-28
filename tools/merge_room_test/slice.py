import sys
s=open(sys.argv[1]+'/aotr_merge.inc',encoding='utf-8',errors='surrogateescape').read().replace('\r\n','\n')
def cut(a,b): i=s.index(a); return s[i:s.index(b,i)]
out="enum { MG_N = 4096, MG_AN_ = 0 };\n"
import re
defs=''.join(l+'\n' for l in s.split('\n') if re.match(r'#define MG_(N|NBITS|MAXK|PAL_MAX|AN|ANBITS|STALE|DEVICE)\b',l))
o=defs+"static volatile LONG g_rgOn = 0, g_rgWanted = 0;\n"+cut("enum { MG_FREE = 0","typedef void (__fastcall* tMgBind)")+cut("static void mgSwitchOff","// ----------------------------------------------------------------")\
 +cut("static __forceinline DWORD mgAlHash","// ---------------------------------------------------------------- the palette of one mesh")\
 +"static bool mgMeshOk(DWORD, DWORD) { return true; }\nstatic bool mgShaderOf(DWORD, MgCtx& c) { c.fx = c.tech = 1; c.view = 0; return true; }\nstatic DWORD mgPaletteSize(const MgCtx&, int* w) { *w = MW_PALETTE; return 100; }\nstatic DWORD __stdcall mgJobExec(DWORD);\n"\
 +cut("static DWORD mgCopiesFor(" if "static DWORD mgCopiesFor(" in s else "static void mgQueue(","// From the flush, in place of n")+cut("static void mgRefuse(","static bool mgTmp(")\
 +cut("static int mgJobPrepare(","// ---------------------------------------------------------------- what a frame costs")
open(sys.argv[2],'w',errors='surrogateescape').write(o)
