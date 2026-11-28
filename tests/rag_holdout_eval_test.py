import copy
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pc.rag_holdout_eval import score, coverage, diagnose


class Tests(unittest.TestCase):
    def setUp(self):
        self.case = {'facts': {'f1': 'Known fact', 'f2': 'Other required fact'}}
        self.row = {'sources': [{'id': 'S1', 'key': 'K1'}], 'answer': 'Facts [S1]', 'finish_reason': 'stop'}
        self.review = {'sha256': 'hash', 'failed_facts': [], 'contradiction': False, 'reason': 'Both facts checked.'}

    def test_all_facts_and_complete_pass(self): self.assertTrue(score(self.case, self.row, self.review, 'hash')['correct'])
    def test_partial_answer_fails(self):
        self.review['failed_facts'] = ['f2']; self.assertFalse(score(self.case, self.row, self.review, 'hash')['correct'])
    def test_changed_reviewed_bytes_rejected(self):
        with self.assertRaises(ValueError): score(self.case, self.row, self.review, 'changed')
    def test_unknown_fact_rejected(self):
        self.review['failed_facts'] = ['not-in-rubric']
        with self.assertRaises(ValueError): score(self.case, self.row, self.review, 'hash')
    def test_truncation_fails_even_if_facts_accepted(self):
        self.row['finish_reason'] = 'length'; self.assertFalse(score(self.case, self.row, self.review, 'hash')['correct'])
    def test_invented_citation_fails(self):
        self.row['answer'] += ' [S1234]'; self.assertFalse(score(self.case, self.row, self.review, 'hash')['correct'])
    def test_oracle_success_does_not_replace_rag_result(self):
        support = {s: s == 'raw' for s in ('raw', 'fused', 'rerank_input', 'selected', 'provided')}
        labels = diagnose(True, False, True, support)
        self.assertIn('rag_regression', labels); self.assertIn('fusion_pool_loss', labels)
        self.assertNotIn('rag_improvement', labels)
    def test_retrieval_and_model_failures_can_coexist(self):
        labels = diagnose(False, False, False, {s: False for s in ('raw', 'fused', 'rerank_input', 'selected', 'provided')})
        self.assertIn('retrieval_pool_miss', labels); self.assertIn('oracle_generation_failure', labels)
    def test_context_present_answer_wrong_is_generation_failure(self):
        labels = diagnose(False, False, True, {s: True for s in ('raw', 'fused', 'rerank_input', 'selected', 'provided')})
        self.assertIn('answer_generation_failure', labels); self.assertNotIn('retrieval_pool_miss', labels)
    def test_nonexistent_witness_rejected(self):
        hit = {'key': 'K1'}
        self.row['retrieval_trace'] = {'batches': [{'hits': [hit]}], 'fused_candidates': [hit],
                                       'rerank_candidates': [hit], 'selected_hits': [hit]}
        review = {s: {'covered_facts': ['f1', 'f2'], 'witness_keys': ['K1']} for s in ('raw', 'fused', 'rerank_input', 'selected', 'provided')}
        review['notes'] = 'Source reviewed.'
        self.assertTrue(all(coverage(self.case, self.row, review).values()))
        review['provided']['witness_keys'] = ['invented']
        with self.assertRaises(ValueError): coverage(self.case, self.row, review)
    def test_nonmonotonic_evidence_rejected(self):
        hit = {'key': 'K1'}
        self.row['retrieval_trace'] = {'batches': [{'hits': [hit]}], 'fused_candidates': [hit],
                                       'rerank_candidates': [hit], 'selected_hits': [hit]}
        review = {s: {'covered_facts': ['f1', 'f2'], 'witness_keys': ['K1']} for s in ('raw', 'fused', 'rerank_input', 'selected', 'provided')}
        review['notes'] = 'Source reviewed.'; review['raw']['covered_facts'] = ['f1']
        with self.assertRaises(ValueError): coverage(self.case, self.row, review)


if __name__ == '__main__': unittest.main()
