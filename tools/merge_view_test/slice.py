import sys
s = open(sys.argv[1], encoding='latin-1').read().replace('\r\n', '\n')
a = s.index('#define MG_FLUSH_AT'); b = s.index('// ---------------------------------------------------------------- building a twin')
open(sys.argv[2], 'w', encoding='latin-1').write(s[a:b])
