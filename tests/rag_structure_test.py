import json
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc.rag_structure import fragments,pdf_records,numerical_layout


class StructureTests(unittest.TestCase):
    def test_table_values_never_prefix_unrelated_prose(self):
        import fitz
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'mixed.pdf';doc=fitz.open();page=doc.new_page()
            page.insert_text((50,80),'Storage Specifications',fontsize=20)
            page.insert_text((50,110),'Table 1. Storage capacities in units',fontsize=9)
            page.insert_text((50,140),'A 41 60 80\nB 52 70 90\nC 63 81 150\nD 74 92 160\nE 85 103 170',fontsize=9)
            page.insert_text((50,260),'Operating Pressure',fontsize=14)
            page.insert_text((50,290),'The operating pressure is a separate physical quantity.\nStorage capacity values do not describe pressure.',fontsize=10)
            doc.save(path);doc.close()
            rows=list(fragments(pdf_records(path)))
            table=next((t,m) for t,m in rows if m['kind']=='table_or_figure')
            prose=next((t,m) for t,m in rows if 'separate physical quantity' in t)
            self.assertIn('Storage capacities',table[1]['heading'])
            self.assertIn('Operating Pressure',prose[1]['heading'])
            self.assertNotIn('150',prose[0]);self.assertNotIn('41',prose[0])
            self.assertFalse(table[1]['numeric_semantics_verified'])

    def test_paragraphs_have_no_midword_overlap_and_do_not_cross_sections(self):
        records=[('Alpha words. '*20,{'kind':'prose','heading':'Alpha','page':1}),
                 ('Continuation words. '*15,{'kind':'prose','heading':'Alpha','page':2}),
                 ('Unrelated beta words. '*20,{'kind':'prose','heading':'Beta','page':2}),
                 ('1 2 3\n4 5 6',{'kind':'table_or_figure','heading':'Table quantities','page':2})]
        rows=list(fragments(records));self.assertEqual(len(rows),3)
        self.assertEqual(rows[0][1]['first_page'],1);self.assertEqual(rows[0][1]['last_page'],2)
        self.assertNotIn('beta',rows[0][0]);self.assertEqual(rows[-1][1]['heading'],'Table quantities')
        self.assertTrue(numerical_layout('A 10 20 30\nB 40 50 60\nC 70 80 90'))


if __name__=='__main__':unittest.main()
