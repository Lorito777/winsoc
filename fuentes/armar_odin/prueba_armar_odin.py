import tarfile,io,lz4.frame,subprocess,os,struct,random,hashlib,glob
S=open('/root/fw/stock/boot.img','rb').read(); os.chdir('t'); mal=0
def limpia():
    for f in glob.glob('AP_*')+glob.glob('WINSOC_AP*'): os.remove(f)
def tar(nom,cosas,gnu=False):
    t=tarfile.open(nom,'w',format=tarfile.GNU_FORMAT if gnu else tarfile.USTAR_FORMAT)
    for n,d in cosas: i=tarfile.TarInfo(n); i.size=len(d); t.addfile(i,io.BytesIO(d))
    t.close(); open(nom,'ab').write(b'd41d8cd98f00b204e9800998ecf8427e  x.tar\n')
def corre(que,bien,cosas=None,nom='AP_X200XX.tar.md5',arg=[],pre=None):
    global mal; limpia()
    if cosas is not None: tar(nom,cosas)
    if pre: pre()
    r=subprocess.run(['./armar']+arg,capture_output=True,text=True); hay=os.path.exists('WINSOC_AP.tar'); san='Sanitizer' in r.stderr or 'runtime error' in r.stderr
    ok=(r.returncode==0)==bien and hay==bien and not san and not os.path.exists('WINSOC_AP.parcial')
    mal+=not ok; l=[x for x in r.stdout.strip().split('\n') if 'NO SE PUDO' in x or 'LISTO' in x]; print('OK ' if ok else 'MAL',que,'|',(l or [r.stdout[-200:]])[0].strip(), r.stderr[:300] if san else ''); return hay and open('WINSOC_AP.tar','rb').read()
base=[('super.img',b'x'*5000),('boot.img',S),('recovery.img',S)]
A=corre('boot.img directo',True,base)
t=tarfile.open('WINSOC_AP.tar'); assert t.getnames()==['boot.img','recovery.img']; bi=t.extractfile('boot.img').read()
open('/tmp/uno.img','wb').write(bi); rr=t.extractfile('recovery.img').read()
for k in [dict(),dict(content_checksum=True,block_checksum=True),dict(store_size=False),dict(block_linked=False,block_size=7,compression_level=9)]:
    B=corre('lz4 %s'%k,True,[('super.img.lz4',b'zz'),('boot.img.lz4',lz4.frame.compress(S,**k))]); mal+=B!=A
C=bytearray(lz4.frame.compress(S,content_checksum=True)); C[5000000]^=0x55; corre('lz4 danado',False,[('boot.img.lz4',bytes(C))])
corre('lz4 cortado',False,[('boot.img.lz4',bytes(C[:3000000]))])
random.seed(1)
for i in range(12):
    D=bytearray(lz4.frame.compress(S)); 
    for _ in range(3): D[random.randrange(7,len(D))]=random.randrange(256)
    limpia(); tar('AP_X200Z.tar',[('boot.img.lz4',bytes(D))]); r=subprocess.run(['./armar'],capture_output=True,text=True)
    if 'Sanitizer' in r.stderr or 'runtime error' in r.stderr: mal+=1; print('MAL fuzz',r.stderr[:300])
corre('sin firmware',False)
corre('sin boot.img',False,[('modem.bin',b'1')])
corre('nombre X205',False,base,'AP_X205XX.tar.md5',['AP_X205XX.tar.md5'])
corre('BL en vez de AP',False,base,'BL_X200XX.tar.md5',['BL_X200XX.tar.md5'])
E=bytearray(S); E[0]=0; corre('cabecera mala',False,[('boot.img',bytes(E))])
E=bytearray(S); n=E.find(b'SEANDROIDENFORCE'); n=S.rfind(b'SEANDROIDENFORCE'); E[n]=0; corre('sin firma Samsung',False,[('boot.img',bytes(E))])
E=bytearray(S); struct.pack_into('>QQQ',E,len(E)-52,2**63,2**63,2**63); corre('pie loco',False,[('boot.img',bytes(E))])
for i in range(30):
    E=bytearray(S)
    for _ in range(4): 
        z=random.choice([random.randrange(8,1700),len(E)-random.randrange(1,64)]); E[z]=random.randrange(256)
    limpia(); tar('AP_X200Z.tar',[('boot.img',bytes(E))]); r=subprocess.run(['./armar'],capture_output=True,text=True)
    if 'Sanitizer' in r.stderr or 'runtime error' in r.stderr: mal+=1; print('MAL fuzz2',r.stderr[:400])
k,_,r_=struct.unpack_from('<III',S,8); p=lambda x:(x+2047)//2048*2048; E=bytearray(S); E[2048+p(k)+p(r_)+5000]^=1
corre('version no probada',False,[('boot.img',bytes(E))]); corre('no probada con --forzar',True,[('boot.img',bytes(E))],arg=['--forzar'])
corre('dos firmwares',False,base,pre=lambda:tar('AP_X200OTRO.tar',base))
os.rename('piezas','p_'); corre('sin piezas',False,base); os.rename('p_','piezas'); limpia()
print('FALLAN' if mal else 'TODO BIEN',mal)
