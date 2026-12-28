import sys
s = open(sys.argv[1], encoding='latin-1').read().replace('\r\n', '\n')
def cut(a, b): i = s.index(a); return s[i:s.index(b, i)]
o = cut('#define PW_SCAN', 'static LONG g_pwLastJobs') + cut('#define PM_AT', 'static void installPoseMates')
# the walk of hkCustRender, up to the point where it has the object (what follows only looks at it)
o += "static LONG g_look = 0;\nstatic LONG walk(DWORD scene, LONG ph) { LONG n = 0;\n" + cut('        DWORD head = (DWORD)(ULONG_PTR)scene + 0xF0', '            if (((const DWORD*)(ULONG_PTR)ob[0])[0xA8 / 4]')
o += "            g_look += ob[0] + ob[0xF8 / 4] + ob[0x110 / 4]; ++n;\n        }\n" + cut('        g_pwScanN[ph] = guard', '    } __except') + "    return n; }\n"
open(sys.argv[2], 'w', encoding='latin-1').write(o)
