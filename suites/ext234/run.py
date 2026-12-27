# run.py write file base extra : each 4 KiB block starts with its number (8 bytes) ; run.py check image : reads run.bin back
import sys,struct,os,subprocess,tempfile
if sys.argv[1]=='write':
    n=(int(sys.argv[3])+(1<<20)+int(sys.argv[4]))//4096
    f=os.open(sys.argv[2],os.O_CREAT|os.O_RDWR); os.posix_fallocate(f,0,n*4096); i=0
    while i<n:
        k=min(256,n-i); os.write(f,b''.join(struct.pack('<Q',i+j+1).ljust(4096,b'\xa5') for j in range(k))); i+=k
    os.fsync(f); os.close(f)
elif sys.argv[1]=='sparse':
    f=os.open(sys.argv[2],os.O_CREAT|os.O_RDWR)
    for i in range(0,1000,2): os.pwrite(f,struct.pack('<Q',i+1).ljust(4096,b'\xa5'),i*4096)
    os.fsync(f); os.close(f)
else:
    m=tempfile.mkdtemp(); subprocess.check_call(['mount','-o','loop,ro',sys.argv[2],m]); bad=[];new=0
    with open(m+'/run.bin','rb') as f:
        i=0
        while (b:=f.read(4096)):
            v=struct.unpack('<Q',b[:8])[0]
            if v==i+1+(1<<40): new+=1
            elif v!=i+1: bad.append(i)
            i+=1
    print('run.bin blocks',i,'rewritten by Windows',new,'wrong',len(bad),bad[:5]); subprocess.call(['umount',m])
