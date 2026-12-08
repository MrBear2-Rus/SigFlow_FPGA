"""L4 on the real shared HTTP transport with a synthetic material and receipt port."""

import hashlib
import json
import time
import unittest
from threading import Thread
from unittest.mock import patch

from tests import test_teaching_http as http_fixture, test_teaching_service as fixture
from sigflow_edu_agent.bootstrap import BootstrapError, from_mapping
from sigflow_edu_agent.http_server import EduAgentState, ServerConfig, create_server
from sigflow_teaching_core.host.reference import ReviewedReference


TOKEN = 'c' * 64
HEADER = 'X-SigFlow-Reference-UI'


class ReceiptPort:
    def __init__(self):
        self.receipts = {}
        self.commits = []
        self.lose_ack = False

    def lookup(self, receipt_id):
        return self.receipts.get(receipt_id)

    def consume(self, receipt_id, project_id, run_id, action_id, state_version):
        receipt = self.receipts[receipt_id]
        replayed = receipt['status'] == 'consumed'
        key = (receipt_id, project_id, run_id, action_id, state_version)
        if replayed:
            assert key in self.commits
        else:
            self.commits.append(key)
            receipt['status'] = 'consumed'
        if self.lose_ack:
            self.lose_ack = False
            raise TimeoutError('synthetic response loss')
        return dict(receipt_id=receipt_id, action_id=action_id, consumed=True,
                    status='consumed', replayed=replayed)


class NativeReferenceHTTPTests(unittest.TestCase):
    open = fixture.TeachingServiceTests.open
    close = fixture.TeachingServiceTests.close
    wait = fixture.TeachingServiceTests.wait
    create = http_fixture.TeachingHTTPTests.create
    request = http_fixture.TeachingHTTPTests.request
    stop = http_fixture.TeachingHTTPTests.stop

    def setUp(self):
        self.reference_ui_token = TOKEN
        self.receipt_port = ReceiptPort()
        self.revoked = False
        self.material_reads = 0
        body = '合成参考解：进位包含三个输入的两两乘积。'
        self.material = ReviewedReference('synthetic-adder', body,
            hashlib.sha256(body.encode()).hexdigest(), ('review-alpha', 'review-beta'))
        fixture.TeachingServiceTests.setUp(self)
        self.server = create_server(EduAgentState(ServerConfig(instance_id='instance',
            ui_token='u1-ui', secrets=('u1-ui', TOKEN), teaching=self.service)))
        self.thread = Thread(target=self.server.serve_forever, kwargs={'poll_interval': .01}, daemon=True)
        self.thread.start()
        self.addCleanup(self.stop)
        _, self.rid = self.create()
        self.run_path = '/api/v1/u2/runs/' + self.rid
        self.path = self.run_path + '/reference'
        state = self.wait(self.rid, 'WaitingStudent')
        self.l1_version = state['state_version']
        for index in (1, 2):
            status, _ = self.request('POST', self.run_path + '/actions',
                dict(kind='hint_next', action_id=f'hint-{index}', expected_version=state['state_version']))
            self.assertEqual(status, 202)
            state = self.wait(self.rid, 'WaitingStudent', state['state_version'])

    def reference_provider(self, binding):
        self.material_reads += 1
        if self.revoked:
            raise ValueError('private verifier diagnostic')
        return self.material

    def native(self, method='GET', suffix='', body=None, **options):
        return self.request(method, self.path + suffix, body, extra={HEADER: TOKEN}, **options)

    def status(self, expected):
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            code, response = self.native()
            if code == 200 and response['data']['status'] == expected:
                return response['data']
            time.sleep(.02)
        self.fail(f'expected native status {expected}, received {code}')

    def challenge(self):
        before = self.status('eligible')
        code, reply = self.native('POST', '/request',
            dict(action_id='request-reference', expected_version=before['state_version']))
        self.assertEqual(code, 202, reply)
        self.assertNotIn('challenge', reply['data'])
        return self.status('awaiting_confirmation')['challenge']

    def receipt(self, challenge, identifier='ui-receipt-1'):
        scope = {key: value for key, value in challenge['receipt_scope'].items() if key != 'issue'}
        scope.update({key: challenge[key] for key in ('challenge_id', 'action_id', 'state_version')})
        self.receipt_port.receipts[identifier] = dict(scope, receipt_id=identifier, status='active')
        return dict(action_id=challenge['action_id'], challenge_id=challenge['challenge_id'],
                    expected_version=challenge['state_version'], receipt_id=identifier)

    def test_default_separate_boundary_and_auth(self):
        with patch.object(self.service, '_reference_ui_token', None):
            self.assertEqual(self.native()[0], 404)
            self.assertNotIn('native_reference', self.request('GET', '/api/v1/capabilities')[1]['data']['teaching'])
        cap = self.request('GET', '/api/v1/capabilities')[1]['data']['teaching']
        self.assertEqual(cap['native_reference']['schema_version'], 'u2.native-reference.v1')
        self.assertFalse(cap['http_l4_available'])
        self.assertNotIn(TOKEN, json.dumps(cap))
        self.assertEqual(self.request('GET', self.path)[0], 401)
        self.assertEqual(self.request('GET', self.path, extra={HEADER: 'bad'})[0], 403)
        self.assertEqual(self.native(learner='foreign')[0], 404)
        self.assertEqual(self.native('GET', '?unexpected=1')[0], 400)
        self.assertEqual(self.request('POST', self.run_path + '/actions',
            dict(kind='reference_request', action_id='ordinary', expected_version=self.l1_version))[0], 403)
        reads = self.material_reads
        self.assertEqual(self.native('POST', '/body', dict(expected_version=self.l1_version))[0], 403)
        self.assertEqual(self.material_reads, reads)

    def test_dual_confirmation_redaction_replay_and_revocation(self):
        challenge = self.challenge()
        self.assertFalse(self.receipt_port.commits)
        self.assertNotIn(self.material.content, str(challenge))
        payload = self.receipt(challenge)
        self.assertEqual(self.native('POST', '/confirm', dict(payload, action_id='different'))[0], 409)
        self.assertEqual(self.native('POST', '/body', dict(expected_version=challenge['state_version']))[0], 403)
        self.assertEqual(self.native('POST', '/confirm', payload)[0], 202)
        confirmed = self.status('confirmed')
        code, reply = self.native('POST', '/body', dict(expected_version=confirmed['state_version']))
        self.assertEqual(code, 200, reply)
        self.assertEqual(reply['data']['content'], self.material.content)
        self.assertNotIn('reviewers', reply['data'])
        self.assertEqual(self.native('POST', '/confirm', payload)[0], 202)
        self.assertEqual(len(self.receipt_port.commits), 1)
        for path in (self.run_path, self.run_path + '/events', self.run_path + '/timeline'):
            data = str(self.request('GET', path)[1])
            self.assertNotIn(self.material.content, data)
            self.assertNotIn(payload['receipt_id'], data)
            self.assertNotIn(challenge['challenge_id'], data)
        self.revoked = True
        self.status('unavailable')
        self.assertEqual(self.native('POST', '/body', dict(expected_version=confirmed['state_version']))[0], 403)

    def test_recovery_reuses_consumed_receipt_and_rejects_changed_revision(self):
        payload = self.receipt(self.challenge())
        self.current = False
        self.assertEqual(self.native('POST', '/confirm', payload)[0], 409)
        self.assertFalse(self.receipt_port.commits)
        self.current = True
        self.receipt_port.lose_ack = True
        self.assertEqual(self.native('POST', '/confirm', payload)[0], 202)
        pending = self.status('reconciliation_required')
        self.assertEqual(self.native('POST', '/body', dict(expected_version=pending['state_version']))[0], 403)
        self.assertEqual(self.native('POST', '/reconcile',
            dict(action_id='recover-original', expected_version=pending['state_version']))[0], 202)
        confirmed = self.status('confirmed')
        self.assertEqual(self.native('POST', '/body', dict(expected_version=confirmed['state_version']))[0], 200)
        self.assertEqual(len(self.receipt_port.commits), 1)


class NativeBootstrapTests(unittest.TestCase):
    def test_token_is_independent_validated_and_redacted(self):
        raw = dict(type='sigflow-bootstrap', protocol='edu.api.v1', instance_id='instance', nonce='nonce',
                   gateway_url='http://127.0.0.1:34567', data_directory='D:/trusted',
                   gateway_token='a'*64, ui_token='b'*64, native_reference_token=TOKEN)
        bootstrap = from_mapping(raw)
        self.assertIn(TOKEN, bootstrap.secrets)
        self.assertNotIn(TOKEN, repr(bootstrap))
        for value in ('', 'invalid', raw['ui_token'], raw['gateway_token']):
            with self.assertRaises(BootstrapError):
                from_mapping(dict(raw, native_reference_token=value))
