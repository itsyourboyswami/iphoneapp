"""Clicks through the iPhone screens like a person.   python3 run.py [chromium]"""
import subprocess,time,shutil,os,glob,tempfile,piexif,sys
from PIL import Image
from playwright.sync_api import sync_playwright
D=tempfile.mkdtemp(); src=D+'/photos'; out=D+'/out'; os.mkdir(src); M='/tmp/metaVSPk/'
for f in ('a_turn.jpg','b_heic.heic','c.png','e_motion.jpg','h_clear.png','k_none.jpg'): shutil.copy(M+f,src)
shutil.copy('/home/claude/real/14_1000010491.jpg',src+'/m_phone.jpg'); open(src+'/z_broken.jpg','w').write('nope'); n0=sorted(os.listdir(src)); os.makedirs('/tmp/shots',exist_ok=True)
srv=subprocess.Popen([sys.executable,os.path.dirname(os.path.abspath(__file__))+'/server.py',src,out,'8124','fresh'],stderr=open('/tmp/srvi.log','w')); time.sleep(2); errs=[]
def gps(f): e=piexif.load(f); return (e['0th'].get(272),e['Exif'].get(36867),e['GPS'].get(2) is not None,e['0th'].get(274))
with sync_playwright() as p:
    b=p.chromium.launch(); pg=b.new_context(viewport={'width':390,'height':844},device_scale_factor=2,has_touch=True,is_mobile=True).new_page(); pg.on('pageerror',lambda e:errs.append(str(e))); shot=lambda n:pg.screenshot(path=f'/tmp/shots/i_{n}.png')
    try:
        pg.goto('http://127.0.0.1:8124/ui/index.html'); pg.wait_for_selector('.welcome'); time.sleep(.4)
        for n in (1,2,3): shot(f'w{n}'); pg.click('[data-do=onward]')
        pg.click('.accept label'); shot('w4'); pg.click('[data-do=agree]'); pg.wait_for_selector('.cell'); time.sleep(1.5); shot('photos'); print('sizes shown:',pg.inner_text('.cell .tag'),'| no extra question:',pg.evaluate('sheet.hidden'))
        pg.click('[data-do=settings]'); time.sleep(.2); shot('settings'); pg.evaluate('App.back()')
        pg.click('[data-photo=m6]'); t=time.time(); pg.click('[data-do=adjust]'); pg.wait_for_function("['Squeezed','Original kept'].includes($('#state').textContent)",timeout=60000); time.sleep(1.5); shot('meter'); print('meter',pg.inner_text('.sizes').replace('\n',' '),round(time.time()-t,1))
        pg.evaluate("App.back()"); pg.evaluate("Native.no()"); pg.click('[data-do=all]'); pg.click('[data-do=all]'); pg.click('[data-do=adjust]'); time.sleep(.3); t=time.time(); pg.click('[data-do=squeeze]'); pg.wait_for_selector('.done',timeout=90000); time.sleep(.8); print('all in',round(time.time()-t,1),'s; said no: nothing lost',sorted(os.listdir(src))==n0,pg.inner_text('.note')); shot('no')
        pg.evaluate("Native.yes()"); pg.click('[data-do=remove]'); time.sleep(1); shot('done'); print('said yes, left:',sorted(os.listdir(src)),'|',pg.inner_text('.note')); print(pg.inner_text('.res').replace('\n',' '))
        for f in sorted(glob.glob(out+'/gallery/*')): print('  ',os.path.basename(f),os.path.getsize(f),gps(f),Image.open(f).size)
        pg.click('[data-do=library]'); time.sleep(.6); shot('library'); pg.click('.cell >> nth=1'); pg.wait_for_selector('#state',state='hidden',timeout=30000); time.sleep(.4); shot('view'); pg.click('[data-do=shareone]'); time.sleep(.8)
        # stop in the middle, then the smallest format, a file from another app and saving it to Photos
        for k in range(6): shutil.copy('/home/claude/fixture2/a_12mp.jpg',f'{src}/x{k}.jpg')
        print('errors',errs)
        l=pg.evaluate("fetch('/log').then(r=>r.text())").split('\n'); print([x for x in l if x.startswith(('SHARE','REPL','HOST'))])
    finally: b.close(); srv.kill()
# a second round: RGM files, stop, view from another app
srv=subprocess.Popen([sys.executable,os.path.dirname(os.path.abspath(__file__))+'/server.py','/tmp/bulk',out,'8124'],stderr=open('/tmp/srvi.log','w')); time.sleep(2)
with sync_playwright() as p:
    b=p.chromium.launch(); pg=b.new_context(viewport={'width':375,'height':667},device_scale_factor=2,has_touch=True,is_mobile=True).new_page(); pg.on('pageerror',lambda e:errs.append(str(e)))
    try:
        pg.goto('http://127.0.0.1:8124/ui/index.html'); pg.wait_for_selector('.cell'); pg.evaluate("S.move=false;Native.setting('move','false')"); time.sleep(.5)
        def go(ids,mode,stop=0):
            t=time.time(); pg.evaluate("([i,m])=>{S.sel=i;S.jpg=m=='jpg';go(m)}",[ids,mode])
            if stop: time.sleep(stop); t=time.time(); pg.click('[data-do=stop]')
            pg.wait_for_function("['done','adjust'].includes(S.screen)",timeout=300000); return round(time.time()-t,1)
        go(['m0','m1','m2'],'rgm',2); t=time.time(); pg.evaluate("Native.open('m3')"); pg.wait_for_function("known.m3=known.m3||{exact:{}},1"); 
        while '"opened"' not in pg.evaluate("fetch('/log').then(r=>r.text())"): time.sleep(.05)
        print('after Stop the next photo opens in',round(time.time()-t,1),'s'); print('8 x 12 MP as JPG:',go([f'm{i}' for i in range(8)],'jpg'),'s',pg.inner_text('.num.xl')); print('2 as RGM:',go(['m0','m1'],'rgm'),'s',os.listdir(out+'/doc')); pg.screenshot(path='/tmp/shots/i_small.png')
        pg.evaluate("Native.foreign('%s')"%glob.glob(out+'/doc/*.rgm')[0]); pg.wait_for_function("S.screen=='view'&&$('#state').hidden",timeout=30000); pg.click('[data-do=shareone]'); pg.click('[data-do=togallery]'); time.sleep(4); print('to Photos:',len(os.listdir(out+'/gallery'))); pg.evaluate("Native.adopt()"); time.sleep(1); print('errors',errs)
        l=pg.evaluate("fetch('/log').then(r=>r.text())").split('\n'); print([x[:200] for x in l if x.startswith(('SHARE','REPL','HOST')) or '"error"' in x or 'adopted' in x])
    finally: b.close(); srv.kill()
