#!/usr/bin/env python3
"""Capture bounded Garlic diagnostics over FTP/HTTP; never contact BinLoader."""
import argparse
import datetime
import ftplib
import json
import pathlib
import urllib.request

FILES=("/data/ps4ai_log.txt","/data/ps4ai_log_prev.txt","/data/USB-KBM.log","/data/USB-KBM-Probe.log","/data/garlic_deploy/result.json")
LIMIT=1024*1024
class LimitReached(Exception): pass


def capture_ftp(host, name, limit=LIMIT):
    data=bytearray(); entry={}; ftp=ftplib.FTP()
    def receive(block):
        left=limit-len(data); data.extend(block[:left])
        if len(block)>left: raise LimitReached()
    try:
        ftp.connect(host,2121,timeout=5); ftp.login()
        # Logs grow past the limit; the newest lines are the ones a diagnosis needs, so keep the tail.
        rest=None
        try: size=ftp.size(name)
        except ftplib.Error: size=None
        if isinstance(size,int) and size>limit: rest=size-limit; entry['tail_from']=rest
        try: ftp.retrbinary('RETR '+name,receive,rest=rest)
        except LimitReached: entry['truncated']=True
    except (OSError,ftplib.Error) as exc: entry['error']=str(exc)[:160]
    finally:
        # An interrupted data transfer leaves a pending control reply: close it, never issue QUIT.
        if not entry.get('truncated'):
            try: ftp.quit()
            except (OSError,ftplib.Error) as exc: entry['cleanup_error']=str(exc)[:160]
        try: ftp.close()
        except (OSError,ftplib.Error) as exc: entry['cleanup_error']=str(exc)[:160]
    return bytes(data),entry


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host',default='192.168.137.2')
    parser.add_argument('--output',type=pathlib.Path)
    parser.add_argument('--key-file',type=pathlib.Path,help='API key file; without it HTTP captures are skipped')
    args=parser.parse_args()
    key=None
    if args.key_file:
        raw=args.key_file.read_bytes().strip(b"\r\n ")
        if not 1<=len(raw)<=248 or any(b<33 or b>126 for b in raw): parser.error('invalid API key file')
        key=raw.decode('ascii')
    stamp=datetime.datetime.now(datetime.timezone.utc)
    output=args.output or pathlib.Path(__file__).resolve().parents[1]/'build'/'diagnostics'/stamp.strftime('%Y%m%dT%H%M%SZ')
    output.mkdir(parents=True,exist_ok=True)
    report={'utc':stamp.isoformat(),'host':args.host,'files':{},'binloader_contacted':False}
    for name in FILES:
        data,entry=capture_ftp(args.host,name)
        if data:
            target=name.replace('/','_').lstrip('_'); (output/target).write_bytes(data)
            entry.update(bytes=len(data),capture=target)
        report['files'][name]=entry
    for endpoint in ('health','openapi.json'):
        if key is None:
            report[endpoint]={'skipped':'API key file required'}
            continue
        try:
            request=urllib.request.Request('http://'+args.host+':8080/'+endpoint,headers={'Authorization':'Bearer '+key})
            with urllib.request.urlopen(request,timeout=5) as response:
                body=response.read(65537)
                report[endpoint]={'status':response.status,'truncated':len(body)>65536}
                (output/(endpoint+'.capture')).write_bytes(body[:65536])
        except (OSError,ValueError) as exc: report[endpoint]={'error':str(exc)[:160]}
    (output/'report.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(output)
    return 0

if __name__=='__main__': raise SystemExit(main())
