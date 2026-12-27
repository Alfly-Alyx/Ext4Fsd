# mkdisk.py dir : fills a mounted disk with the files of the test
import os,struct,subprocess as sp,sys
r=os.fsencode(sys.argv[1]); os.chdir(r)
def w(n,t=None):
    with open(n,'wb') as f: f.write(t or b'content of '+n)
for d in (b'attr',b'empty',b'emptyidx',b'names',b'big',b'del/a/empty',b'tree/etc',b'tree/var/log/journal',b'tree/home/empty',b'tree/usr/bin'): os.makedirs(d)
def x(n,k,v): os.setxattr(n,k,v)
acl=lambda n,*o: sp.check_call(['setfacl',*o,'-m','u:1234:rwx',n])
A=b'attr/'
for n in 'none acl dos stream selinux cap xdg mixed manyattr'.split(): w(A+n.encode()+b'.txt')
acl(A+b'acl.txt'); x(A+b'dos.txt','user.DOSATTRIB',b'\0\0\5\0\5\0\0\0\x11\0\0\0 \0\0\0')
x(A+b'stream.txt','user.DosStream.Zone.Identifier:$DATA',b'[ZoneTransfer]\0'); x(A+b'selinux.txt','security.selinux',b'system_u:object_r:etc_t:s0\0')
sp.check_call(['setcap','cap_net_raw+ep',A+b'cap.txt']); x(A+b'xdg.txt','user.xdg.origin.url',b'https://example.com/a')
acl(A+b'mixed.txt'); x(A+b'mixed.txt','user.first',b'one'); x(A+b'mixed.txt','security.selinux',b'label\0'); x(A+b'mixed.txt','user.second',b'two'); 
for i in range(20): x(A+b'manyattr.txt','user.attribute%02d'%i,b'v%02d'%i)
w(b'tree/etc/hostname'); w(b'tree/var/log/journal/system.log',b'log'*50000); acl('tree/var/log/journal'); acl('tree/var/log/journal','-d'); acl('tree/var/log/journal/system.log'); w(b'tree/usr/bin/ping',b'ELF'*9000); sp.check_call(['setcap','cap_net_raw+ep','tree/usr/bin/ping'])
for i in range(3000): w(b'emptyidx/file_with_a_long_name_%05d'%i,b'x')
os.sync()
for n in os.listdir(b'emptyidx'): os.unlink(b'emptyidx/'+n)
for i in range(500): w(b'big/f%04d'%i,b'x')
N=b'names/'
for n in ('\U0001F600.txt','a\U0001F600b\U0001F44D\U0001F3FD.txt','\u00e9\u4e2d.txt','\U0010FFFD.txt','todelete\U0001F600.txt','torename\U0001F600.txt'): w(N+n.encode())
os.mkdir(N+'dir\U0001F4C1'.encode()); w(N+'dir\U0001F4C1/in\U0001F600.txt'.encode())
# names written by the older versions of the driver
for n in ('old\U0001F600.txt','olddel\U0001F600.txt'): w(N+b''.join(struct.pack('>H',0)*0+chr(u).encode('utf-8','surrogatepass') for u in struct.unpack('<%dH'%(len(n.encode('utf-16le'))//2),n.encode('utf-16le'))))
w(N+b'bad\xff.txt')
