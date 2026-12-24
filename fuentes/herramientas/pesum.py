import sys,struct
p=sys.argv[1]; d=bytearray(open(p,'rb').read())
pe=struct.unpack_from('<I',d,0x3c)[0]; off=pe+24+64
struct.pack_into('<I',d,off,0)
s=0
for i in range(0,len(d)-len(d)%2,2):
    s+=d[i]|(d[i+1]<<8); s=(s&0xffff)+(s>>16)
if len(d)%2: s+=d[-1]; s=(s&0xffff)+(s>>16)
s=(s&0xffff)+(s>>16); s+=len(d)
struct.pack_into('<I',d,off,s&0xffffffff); open(p,'wb').write(d); print(hex(s))
