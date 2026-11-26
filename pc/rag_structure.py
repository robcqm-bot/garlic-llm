"""Conservative source segmentation: keep section and numerical-layout boundaries."""
from __future__ import annotations
from collections import Counter
import re


def text_lines(block):
    return [''.join(span['text'] for span in line['spans']).strip() for line in block['lines']]


def numerical_layout(text):
    tokens=re.findall(r'\S+',text)
    return len(tokens)>=12 and sum(bool(re.fullmatch(r'[−+\-]?\d[\d.,%–−+\-]*',t)) for t in tokens)/len(tokens)>.28


def pdf_records(path):
    import fitz
    heading='';chapter=''
    with fitz.open(path) as doc:
        for page in doc:
            blocks=[b for b in page.get_text('dict')['blocks'] if b['type']==0 and any(s['text'].strip() for l in b['lines'] for s in l['spans'])]
            sizes=Counter()
            for b in blocks:
                for line in b['lines']:
                    for span in line['spans']:sizes[round(span['size'],1)]+=len(span['text'])
            usable=[b for b in blocks if b['bbox'][1]>=page.rect.height*.055 and b['bbox'][3]<=page.rect.height*.95]
            numeric=[b for b in usable if numerical_layout(' '.join(text_lines(b))) and b['bbox'][3]-b['bbox'][1]>35]
            prose_sizes=Counter()
            for b in usable:
                if b in numeric:continue
                for line in b['lines']:
                    for span in line['spans']:
                        if span['size']<=14:prose_sizes[round(span['size'],1)]+=len(span['text'])
            body=prose_sizes.most_common(1)[0][0] if prose_sizes else (sizes.most_common(1)[0][0] if sizes else 10)
            captions=[b for b in usable if re.match(r'^(?:Table|Tabla|Figure|Figura)\s+\d', ' '.join(text_lines(b)),re.I)]
            regions=[]
            for b in numeric:
                x0,y0,x1,y1=b['bbox']
                above=[c for c in captions if c['bbox'][1]<=y0 and y0-c['bbox'][3]<120 and c['bbox'][2]>=x0 and c['bbox'][0]<=x1]
                caption=max(above,key=lambda c:c['bbox'][1]) if above else None
                regions.append((min(y0,caption['bbox'][1]) if caption else y0,y1,x0,x1,
                                ' '.join(text_lines(caption)) if caption else 'Numerical layout; table/axis semantics not established'))
            assigned=set();records=[]
            for top,bottom,left,right,label in regions:
                members=[b for b in usable if id(b) not in assigned and b['bbox'][1]>=top-2 and b['bbox'][3]<=bottom+2 and b['bbox'][2]>=left-8 and b['bbox'][0]<=right+8]
                if not members:continue
                for b in members:assigned.add(id(b))
                text='\n'.join('\n'.join(text_lines(b)) for b in sorted(members,key=lambda b:(b['bbox'][1],b['bbox'][0])))
                records.append((top,0,text,{'kind':'table_or_figure','heading':label,'chapter':chapter,'numeric_semantics_verified':False,'page':page.number+1}))
            # Read the left column before the right; full-width blocks retain their band.
            remaining=[b for b in usable if id(b) not in assigned]
            spanning=[b for b in remaining if b['bbox'][0]<page.rect.width*.4 and b['bbox'][2]>page.rect.width*.6]
            def order(b):
                band=sum(s['bbox'][3]<b['bbox'][1] for s in spanning)
                column=0 if b in spanning else (1 if b['bbox'][0]<page.rect.width*.5 else 2)
                return band,column,b['bbox'][1]
            for b in sorted(remaining,key=order):
                raw=' '.join(text_lines(b))
                small=max(s['size'] for l in b['lines'] for s in l['spans'])<body*.95
                if numerical_layout(raw) or (small and len(raw)<300 and (re.match(r'^(Figure|Figura)\s+\d',raw) or len(re.findall(r'\d',raw))>=3)):
                    records.append((b['bbox'][1],0,raw,{'kind':'table_or_figure','heading':next((' '.join(text_lines(c)) for c in captions if c['bbox'][0]<b['bbox'][2] and c['bbox'][2]>b['bbox'][0]),'Numerical layout; semantics unverified'),'chapter':chapter,'numeric_semantics_verified':False,'page':page.number+1}))
                    continue
                lines=[];heading_parts=[];previous_bottom=None
                for line in b['lines']:
                    text=''.join(s['text'] for s in line['spans']).strip()
                    if not text:continue
                    large=max(s['size'] for s in line['spans'])>=body*1.08
                    bold=all(s['flags']&16 for s in line['spans'] if s['text'].strip())
                    is_heading=(large or (bold and max(s['size'] for s in line['spans'])>=body*.98)) and len(text)<150 and not re.search(r'[.;,:]$',text) and not re.match(r'^[\d\W]+$',text)
                    if lines and previous_bottom is not None and line['bbox'][1]-previous_bottom>body*.3:
                        records.append((b['bbox'][1],1,' '.join(lines),{'kind':'prose','heading':heading,'chapter':chapter,'page':page.number+1}));lines=[]
                    if is_heading:
                        if lines:
                            records.append((b['bbox'][1],1,' '.join(lines),{'kind':'prose','heading':heading,'chapter':chapter,'page':page.number+1}));lines=[]
                        heading_parts.append(text);heading=' '.join(heading_parts)
                        if large and max(s['size'] for s in line['spans'])>=body*1.8 and text.lower() not in ('contents','índice'):chapter=heading
                    else:lines.append(text);heading_parts=[]
                    previous_bottom=line['bbox'][3]
                if lines:records.append((b['bbox'][1],1,' '.join(lines),{'kind':'prose','heading':heading,'chapter':chapter,'page':page.number+1}))
            # The records were appended in reading order. Tables are independent,
            # never prefixes of a prose fragment about a different quantity.
            for _,_,text,meta in records:
                if len(text.strip())>=20:yield text,meta


def fragments(records,size=1800):
    """Pack whole paragraphs; merge only an adjacent continuation of the same section."""
    pending=[];metadata=None;length=0
    for text,meta in records:
        signature=(meta.get('heading',''),meta.get('chapter',''),meta['kind'])
        previous=(metadata.get('heading',''),metadata.get('chapter',''),metadata['kind']) if metadata else None
        same=signature==previous and meta['kind']=='prose' and meta.get('page',0)<=metadata.get('last_page',0)+1 if metadata else False
        if pending and (not same or length+len(text)+2>size):
            yield '\n\n'.join(pending),metadata;pending=[];length=0;metadata=None
        # A large paragraph/table is split only inside that record; its caption
        # is repeated in metadata, not silently mixed with subsequent prose.
        if len(text)>size:
            start=0
            while start<len(text):
                end=min(start+size,len(text))
                if end<len(text):
                    boundary=text.rfind('\n' if meta['kind']!='prose' or meta.get('preserve_indentation') else ' ',start+size//2,end)
                    if boundary>start:end=boundary
                yield (text[start:end].strip('\n') if meta.get('preserve_indentation') else text[start:end].strip()),{**meta,'first_page':meta.get('page'),'last_page':meta.get('page')}
                start=end
            continue
        if metadata is None:metadata={**meta,'first_page':meta.get('page'),'last_page':meta.get('page')}
        else:metadata['last_page']=meta.get('page')
        pending.append(text);length+=len(text)+2
    if pending:yield '\n\n'.join(pending),metadata
