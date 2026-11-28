import json
from decimal import Decimal
from pathlib import Path
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from pc import rag_numbers as num


class NumberTests(unittest.TestCase):
    def test_one_correct_result_does_not_validate_an_unchecked_second_number(self):
        question='Deposit 1000 at 10% for three years.'
        raw=json.dumps({'checks':[{'id':1,'status':'calculation','source':'question','quote':question,'expression':'1000*(1+0.1)**3'}]})
        bad=num.check(raw,num.claims('The final balance is 1331 and the interest is 999.'),question,[])
        self.assertFalse(bad[0]['mechanical_check_passed'])
        good=num.check(raw,num.claims('After three years at 10%, the final balance is 1331.'),question,[])
        self.assertTrue(good[0]['mechanical_check_passed'])

    def test_exact_calculation_and_no_generated_code_execution(self):
        self.assertEqual(num.calculate('100*(1+0.05)**3-100')[0],Decimal('15.762500'))
        for expression in ['__import__("os").system("echo x")','x+1','2**999','1/0','1e100','[1][0]','True+1','1+']:
            with self.assertRaises(ValueError,msg=expression):num.calculate(expression)

    def test_false_compound_number_is_rejected_and_correct_one_checked(self):
        question='100 units at 5% for 3 years.'
        def review():return json.dumps({'checks':[{'id':1,'status':'calculation','source':'question','quote':question,'expression':'100*(1+0.05)**3-100'}]})
        bad=num.check(review(),num.claims('Interest is 15.25.'),question,[])
        self.assertFalse(bad[0]['mechanical_check_passed'])
        good=num.check(review(),num.claims('Interest is 15.7625.'),question,[])
        self.assertTrue(good[0]['mechanical_check_passed'])
        question='Depósito de 1000 unidades al 10% durante tres años.'
        raw=json.dumps({'checks':[{'id':1,'status':'calculation','source':'question','quote':question,'expression':'1000*(1+0.1)**3'}]})
        self.assertTrue(num.check(raw,num.claims('Valor final1331 = 1331.'),question,[])[0]['mechanical_check_passed'])

    def test_fake_quotes_and_unrelated_numbers_fail_and_whitespace_only_is_recorded(self):
        sources=[{'id':'S1','text':'The reference value is\n30 percent for this quantity.'}]
        def review(quote):return json.dumps({'checks':[{'id':1,'status':'direct','source':'S1','quote':quote,'expression':''}]})
        rows=num.check(review('The reference value is 30 percent'),num.claims('The value is 30 percent. [S1]'),'',sources)
        self.assertTrue(rows[0]['mechanical_check_passed']);self.assertEqual(rows[0]['quote_match'],'whitespace_only')
        rows=num.check(review('The reference value is 30 percent'),num.claims('The value is 150 percent.'),'',sources)
        self.assertFalse(rows[0]['mechanical_check_passed'])
        rows=num.check(review('Invented source says 30 percent'),num.claims('The value is 30 percent.'),'',sources)
        self.assertFalse(rows[0]['mechanical_check_passed'])
        with self.assertRaises(ValueError):num.check('{"checks":[]}',num.claims('Value30 = 30.'),'',sources)
        with self.assertRaises(ValueError):num.check('{"checks":[],"checks":[]}',num.claims('Value is 30.'),'',sources)

    def test_no_claims_or_bounded_overflow_never_calls_gpu(self):
        class Client:
            def post_json(self,*a):raise AssertionError('no GPU call expected')
        self.assertEqual(num.audit(Client(),'question','No numerical claim.',[])['status'],'no_digit_claims')
        self.assertEqual(num.audit(Client(),'question','\n'.join('Value is '+str(i) for i in range(12)),[])['status'],'claim_bound_exceeded')


if __name__=='__main__':unittest.main()
