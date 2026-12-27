import os,sys
os.chdir(sys.argv[1])
for d in (b'names',b'win',b'names/dir\xf0\x9f\x93\x81'):
    for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
        p=d+b'/'+n; c=open(p,'rb').read()[:60] if os.path.isfile(p) else b'<dir>'
        try: n.decode(); u='utf-8 ok'
        except UnicodeDecodeError: u='NOT UTF-8'
        print(' ',d,n,u,c)
print('  removed directory still there:',os.path.exists('del'))
for n in sorted(os.listdir('attr')):
    a=os.listxattr('attr/'+n); print('  xattr',n,open('attr/'+n,'rb').read()[:40],len(a),[(k,os.getxattr('attr/'+n,k)[:20]) for k in a[:4]])
