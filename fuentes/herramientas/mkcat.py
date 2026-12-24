#!/usr/bin/env python3
# mkcat.py out.cat file1 [file2...]  -> contenido CTL (DER) de un catalogo; luego se firma con openssl cms
import sys, hashlib, struct, time, os, subprocess
def L(n):
    if n<0x80: return bytes([n])
    b=n.to_bytes((n.bit_length()+7)//8,'big'); return bytes([0x80|len(b)])+b
def T(tag,c): return bytes([tag])+L(len(c))+c
SEQ=lambda *x: T(0x30,b''.join(x)); SET=lambda *x: T(0x31,b''.join(sorted(x)))
OCT=lambda b: T(0x04,b); NUL=b'\x05\x00'
def OID(s):
    p=[int(x) for x in s.split('.')]; o=bytes([40*p[0]+p[1]])
    for v in p[2:]:
        e=[v&0x7f]; v>>=7
        while v: e.append(0x80|(v&0x7f)); v>>=7
        o+=bytes(reversed(e))
    return T(0x06,o)
BMP=lambda s: T(0x1e,s.encode('utf-16-be'))
INT=lambda n: T(0x02,n.to_bytes(max(1,(n.bit_length()+8)//8),'big'))
def pehash(data):
    # hash Authenticode (SHA1) de un PE
    pe=struct.unpack_from('<I',data,0x3c)[0]; opt=pe+24
    magic=struct.unpack_from('<H',data,opt)[0]; dd=opt+(112 if magic==0x20b else 96)
    cks=opt+64; sec=dd+4*8
    secoff,secsz=struct.unpack_from('<II',data,sec)
    end=secoff if secoff else len(data)
    h=hashlib.sha1(); h.update(data[:cks]); h.update(data[cks+4:sec]); h.update(data[sec+8:end]); return h.digest()
out=sys.argv[1]; members=[]
for f in sys.argv[2:]:
    d=open(f,'rb').read(); name=os.path.basename(f).lower()
    if d[:2]==b'MZ':
        dg=pehash(d); oid='1.3.6.1.4.1.311.2.1.15'; val=SEQ(T(0x03,b'\x00'),T(0xa0,T(0xa2,T(0x80,'<<<Obsolete>>>'.encode('utf-16-be')))))
    else:
        dg=hashlib.sha1(d).digest(); oid='1.3.6.1.4.1.311.2.1.25'; val=T(0x03,b'\x00') # flat file
    tag=dg.hex().upper().encode('utf-16-le')+b'\0\0'
    namev=SEQ(OID('1.3.6.1.4.1.311.12.2.1'),SET(OCT(SEQ(BMP('File'),INT(0x10010001),OCT(name.encode('utf-16-le')+b'\0\0')))))
    ind=SEQ(OID('1.3.6.1.4.1.311.2.1.4'),SET(SEQ(SEQ(OID(oid),val),SEQ(SEQ(OID('1.3.14.3.2.26'),NUL),OCT(dg)))))
    members.append(SEQ(OCT(tag),SET(namev,ind)))
ctl=SEQ(SEQ(OID('1.3.6.1.4.1.311.12.1.1')),OCT(os.urandom(16)),T(0x17,time.strftime('%y%m%d%H%M%SZ',time.gmtime()).encode()),
        SEQ(OID('1.3.6.1.4.1.311.12.1.2'),NUL),SEQ(*members))
open(out+'.ctl','wb').write(ctl)
d=os.path.dirname(os.path.abspath(__file__))
subprocess.check_call(['openssl','cms','-sign','-binary','-nodetach','-outform','DER','-md','sha256','-nosmimecap',
  '-econtent_type','1.3.6.1.4.1.311.10.1','-signer',d+'/winsoc_test.crt','-inkey',d+'/winsoc_test.key','-in',out+'.ctl','-out',out])
os.remove(out+'.ctl')
