"""Stands in for the iPhone: same logic, same engine, same screens, photos from a folder.   python3 server.py <photos> <out> [port] [fresh]"""
import ctypes,sys,os,io,shutil,queue,json,threading,subprocess
from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer
from PIL import Image,ImageOps
import pillow_heif; pillow_heif.register_heif_opener()
P,O=sys.argv[1:3]; PORT=int(sys.argv[3]) if len(sys.argv)>3 else 8124; FRESH='fresh' in sys.argv; H=os.path.dirname(os.path.abspath(__file__)); UI=os.environ.get('UI',H+'/../RGBMix/ui')
shutil.rmtree(O,ignore_errors=True); os.makedirs(O+'/gallery'); os.makedirs(O+'/doc'); ids={f'm{i}':P+'/'+f for i,f in enumerate(sorted(os.listdir(P)))}
ev=queue.Queue(); log=[]; st=dict(agreed=not FRESH,move=True,jpg=True,yes=True); L=ctypes.CDLL(os.environ.get('CORE','/tmp/core.so')); F=ctypes.CFUNCTYPE(ctypes.c_void_p,*[ctypes.c_char_p]*5); hold={}
def emit(s): ev.put(s); log.append(s)
def host(w,a,b,c,d):
    if w=='read': shutil.copyfile(ids[a],b)
    elif w=='readUri': shutil.copyfile(a,b)
    elif w=='name': return os.path.basename(ids[a])
    elif w=='source': return ids[a]
    elif w=='why': return '-'
    elif w=='decode':
        try: i=Image.open(b).convert('RGBA')
        except Exception: return 'err unreadable'
        open(c,'wb').write(i.tobytes()); return '%d %d'%i.size
    elif w=='save':
        D=O+('/gallery' if d else '/doc'); r,e=os.path.splitext(a); t=f'{D}/{a}'; k=1
        while os.path.exists(t): t=f'{D}/{r} ({k}){e}'; k+=1
        shutil.copyfile(b,t); return t
    elif w=='canReplace': return '1'
    elif w=='thumbnail': Image.open(a).save(b,'JPEG')
    elif w=='emit': emit(a)
    elif w=='share': log.append('SHARE '+' '.join(f'{os.path.basename(x)}:{os.path.getsize(x)}' for x in a.split()))
    return ''
@F
def cb(*a):
    try: r=host(*[x.decode() for x in a])
    except FileNotFoundError: r='err missing'
    except Exception as e: r='err failed'; log.append('HOST '+repr(e))
    b=ctypes.create_string_buffer((r or '').encode()); hold[threading.get_ident()]=b; return ctypes.addressof(b)
L.core_new.restype=ctypes.c_void_p; L.core_new.argtypes=[F,ctypes.c_char_p,ctypes.c_char_p,ctypes.c_int]; L.core_call.restype=ctypes.c_char_p; L.core_call.argtypes=[ctypes.c_void_p]+[ctypes.c_char_p]*4
K=L.core_new(cb,(O+'/cache').encode(),(O+'/files').encode(),2)
def core(w,a='',b='',c=''): return L.core_call(K,w.encode(),str(a).encode(),str(b).encode(),str(c).encode()).decode()
def start(): emit(json.dumps(dict(on='start',agreed=st['agreed'],move=st['move'],jpg=st['jpg'],manageable=False,managed=False,top=47,access='yes')))
def photos(on='photos'): emit(json.dumps(dict(on=on,access='yes',items=[dict(id=k,name=os.path.basename(v),size=0) for k,v in ids.items() if os.path.exists(v)]))); emit(json.dumps(dict(on='sizes',of={k:os.path.getsize(v) for k,v in ids.items() if os.path.exists(v)})))
def call(f,q):
    if f=='ready': start(); photos()
    elif f=='agree': st['agreed']=True; start()
    elif f=='setting': st[q[0]]=q[1]=='true'; core('jpg',q[1]) if q[0]=='jpg' else 0; start()
    elif f=='allow': photos()
    elif f=='pick': photos('picked')
    elif f in('yes','no'): st['yes']=f=='yes'
    elif f=='replace':
        if not st['yes']: return emit('{"on":"notreplaced"}')
        l=[x.split('\t') for x in core('sources',q[0]).split('\n') if x]; [os.remove(x[1]) for x in l]; core('gone',','.join(x[0] for x in l)); log.append(f'REPLACED {len(l)}'); emit(json.dumps(dict(on='replaced',n=len(l)))); photos()
    elif f=='adopt': core('adopt',','.join(O+'/doc/'+x for x in os.listdir(O+'/doc')))
    else: core(f,*q[:3])
SHIM='''<script>window.IOS=true;const post=(n,...a)=>{post.c=(post.c||Promise.resolve()).then(()=>fetch('/call/'+n,{method:'POST',body:a.join('\\n')}))};window.Native=new Proxy({},{get:(_,n)=>(...a)=>post(n,...a)});(async()=>{await new Promise(r=>addEventListener('load',r));for(;;){const m=await(await fetch('/next')).json();if(m)App.on(m)}})()</script>'''
class R(BaseHTTPRequestHandler):
    def log_message(s,*a): pass
    def out(s,d,t='application/octet-stream'):
        try: s.send_response(200 if d else 404); s.send_header('Content-Type',t); s.send_header('Cache-Control','no-store'); s.send_header('Content-Length',str(len(d))); s.end_headers(); s.wfile.write(d)
        except OSError: pass
    def do_POST(s): b=s.rfile.read(int(s.headers.get('Content-Length',0))).decode().split('\n'); log.append(f'CALL {s.path[6:]} {b}'); call(s.path[6:],b+['']*3); s.out(b'ok')
    def do_GET(s):
        p=s.path
        if p=='/next':
            try: s.out(ev.get(timeout=8).encode(),'application/json')
            except queue.Empty: s.out(b'null','application/json')
        elif p=='/log': s.out('\n'.join(log).encode())
        elif p.startswith('/thumb/'):
            try: i=ImageOps.exif_transpose(Image.open(ids[p[7:]])).convert('RGB'); i.thumbnail((400,400)); b=io.BytesIO(); i.save(b,'JPEG'); s.out(b.getvalue(),'image/jpeg')
            except Exception: s.out(b'')
        else:
            f=core('preview',p[3:]) if p.startswith('/f/') else core('thumb',p[5:]) if p.startswith('/lib/') else UI+'/'+os.path.basename(p); d=open(f,'rb').read() if f and os.path.isfile(f) else b''
            if p.endswith('index.html'): d=d.replace(b'<script src="app.js">',SHIM.encode()+b'<script src="app.js">')
            s.out(d,{'html':'text/html','css':'text/css','js':'text/javascript','bmp':'image/bmp','jpg':'image/jpeg'}.get(p.rsplit('.',1)[-1],'application/octet-stream'))
ThreadingHTTPServer(('127.0.0.1',PORT),R).serve_forever()
