"""Copies the queue and worker code out of the real src/aotr_texjobs.inc (and the index out of aotr_texcache.inc) for texburst_test.cpp."""
import sys
from pathlib import Path
src = Path(sys.argv[1]); out = Path(sys.argv[2])
def cut(t, a, b):
    i = t.index(a); return t[i:t.index(b, i)]
j = (src / "aotr_texjobs.inc").read_text(); c = (src / "aotr_texcache.inc").read_text()
out.write_text("\n".join([
    cut(j, "static HANDLE g_txjSem", "static TxjLive g_txjLive"),
    cut(j, "static LONG g_txjThreads", "static volatile LONG64 g_txjInflight"),
    cut(j, "static DWORD WINAPI txjWorker", "// ---------------------------------------------------------------- game thread: chains"),
    cut(c, "#define TXC_IXN", "\n") , cut(c, "static volatile LONG g_txcIxLost", "\n"),
    cut(c, "static int txcIxFind", "// ---------------------------------------------------------------- read / write")]))
