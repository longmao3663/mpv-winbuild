from pathlib import Path
from struct import pack
here=Path(__file__).parent.resolve()/'FEL-双层'/'BDMV'
def num(n,w=2):return n.to_bytes(w,'big')
def sized(data,w=2):return num(len(data),w)+data
def entry(pid,attr,dv=False):
    ref=b'\x02\0\0' if dv else b'\x01'
    return sized((ref+num(pid)).ljust(9,b'\0'),1)+sized(attr.ljust(5,b'\0'),1)
stn=sized(bytes([0,0,1,1,0,0,0,0,0,1,0,0,0,0])+entry(0x1011,b'\x24\x81\x60')+
          entry(0x1100,b'\x81\x31eng')+entry(0x1015,b'\x24\x61\x60',True))
def playlist(plid,items):
    main=sub=marks=b''
    for i,(ix,offset,duration) in enumerate(items):
        clip=f'{ix:05}M2TS'.encode()
        start=(8+ix)*45000+offset*45045
        t=pack('>II',start,start+duration*45045)
        main+=sized(clip+num(1 if not i else 5)+bytes(1)+t+bytes(12)+stn)
        sub+=sized(clip+num(2 if not i else 10,4)+bytes(1)+t+num(i)+num(start,4))
        marks+=pack('>BBHIHI',0,1,i,start,65535,0)
    sp=sized(bytes([0,10,0,0,0,len(items)])+sub,4)
    pl=sized(bytes(2)+num(len(items))+num(1)+main+sp,4)
    out=b'MPLS0300'+num(58,4)+num(58+len(pl),4)+bytes(24)+sized(b'\0\1'+bytes(12),4)
    (here/'PLAYLIST'/f'{plid:05}.mpls').write_bytes((out+pl+sized(num(len(items))+marks,4)).ljust(2048,bytes(1)))
playlist(800,[(1,1,6),(2,2,6)])
playlist(801,[(1,0,12)])
playlist(802,[(1,1,6),(2,2,6)]*10)
