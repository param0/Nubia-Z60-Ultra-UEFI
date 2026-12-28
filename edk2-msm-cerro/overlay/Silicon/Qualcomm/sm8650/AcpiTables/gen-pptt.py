# gen-pptt.py -> Pptt.aml: топология и кэши SM8650 для Windows + узел ID (тип 2).
# Узел ID обязан стоять первым: QNN (NPU) ищет его побайтно со смещения 0x24. L1/L2 - пара семейство/чип X Elite (0x88/0x22B):
# QNN под Windows собран без SM8650 (0x22D), а команды этой пары на Hexagon V75 работают (проверено 23.12.2026).
import struct,os
b=bytearray(36)
def add(x): o=len(b); b.extend(x); return o
idn=add(struct.pack('<BBHIQQHHH',2,30,0,int.from_bytes(b'QCOM','little'),0x88,0x22B,1,0,0))
def cache(size,ways,kind,nxt=0,line=64): return add(struct.pack('<BBHIIIIBBH',1,24,0,0x7F,nxt,size,size//ways//line,ways,{'d':0,'i':4,'u':8}[kind]|2,line))
def cpu(fl,par,uid,res): return add(struct.pack('<BBHIIII',0,20+4*len(res),0,fl,par,uid,len(res))+struct.pack('<%dI'%len(res),*res))
K=1024; l3=cache(12*K*K,16,'u'); pkg=cpu(0x1,0,0,[l3,idn])
def core(uids,l1,l1w,l2,l2w):
    for i,u in enumerate(uids):
        if i==0 or not shared: c2=cache(l2,l2w,'u'); 
        r=[cache(l1,l1w,'d',c2),cache(l1,l1w,'i',c2)]; cpu(0xA,pkg,u,r+[c2])
shared=True;  core([0,1],32*K,4,512*K,8)          # Cortex-A520, L2 общий на пару
shared=False; core([2,3,4,5,6],64*K,4,512*K,8)     # Cortex-A720
core([7],64*K,4,2048*K,8)                           # Cortex-X4
b[0:36]=struct.pack('<4sIBB6s8sI4sI',b'PPTT',len(b),2,0,b'QCOM  ',b'QCOMEDK2',0x8650,b'QCOM',1); b[9]=(-sum(b))&255
open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'Pptt.aml'),'wb').write(b); print(len(b),'байт, сумма',sum(b)&255)
