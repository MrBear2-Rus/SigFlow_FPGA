"""Opt-in U2 extension on U1's existing authenticated HTTP server."""
import re
from urllib.parse import parse_qs,urlsplit

from .errors import AgentError
from .teaching_store import identifier
from .teaching import REFERENCE_SCHEMA, SCHEMA

PREFIX='/api/v1/u2'


def capabilities(service):
    course = getattr(service.runtime.factory, 'course_readiness', {})
    result = dict(schema_version=SCHEMA,available=True,base_path=PREFIX,waiting_is_terminal=False,
        starts_jobs_without_approval=False,http_l4_available=False,
        owner_identity='UI-asserted X-Learner-ID; not independent learner authentication',
        teaching_memory_configured=service.runtime.teaching_memory_configured,
        model_available=bool(getattr(service.runtime.factory,'model_available',False)),
        model_source=getattr(service.runtime.factory, 'model_source', 'none'),
        model_reason=getattr(service.runtime.factory, 'model_reason', 'model_unconfigured'),
        model_connectivity='unverified',
        course_configured=bool(getattr(service.runtime.factory,'course_enabled',False)),
        course_available=course.get('database') == 'ready' and course.get('retrieval') == 'ready',
        course_reason=course.get('reason', 'course_readiness_not_reported'),
        prediction_configured=bool(getattr(service.runtime.factory,'prediction_available',False)))
    if service.native_reference_enabled:
        result['native_reference'] = dict(schema_version=REFERENCE_SCHEMA, available=True)
    return result


def _one(handler,name):
    values=handler.headers.get_all(name,[])
    if len(values)!=1:
        raise AgentError('INVALID_ARGUMENT','required teaching header missing or repeated',http_status=400)
    return identifier(values[0])


def _cursor(value):
    if type(value) is not str or re.fullmatch(r'0|[1-9][0-9]{0,18}',value) is None or int(value)>=2**63:
        raise AgentError('INVALID_ARGUMENT','invalid teaching cursor',http_status=400)
    return int(value)


def _action_body(handler):
    """Translate the public host action contract to the shared-core port.

    The desktop/native host wire uses expected_version. SharedTeachingAdapter
    deliberately has a separate in-process DTO using expected_state_version.
    Do not expose that implementation detail or accept both keys on HTTP.
    """
    body = dict(handler._read_json_body())
    if 'expected_version' not in body or 'expected_state_version' in body:
        raise AgentError('INVALID_ARGUMENT','expected_version is required',http_status=400)
    _cursor(body['expected_version'])
    body['expected_state_version'] = body.pop('expected_version')
    return body


_REFERENCE_PATH = re.compile(PREFIX + r'/runs/(run-[1-9][0-9]{0,18})/reference(?:/(request|confirm|body|reconcile))?')
_REFERENCE_FIELDS = {
    'request': {'action_id', 'expected_version'},
    'confirm': {'action_id', 'expected_version', 'challenge_id', 'receipt_id'},
    'body': {'expected_version'},
    'reconcile': {'action_id', 'expected_version'},
}


def _dispatch_reference(handler, service, method, match):
    run_id, operation = match.groups()
    if not service.native_reference_enabled or method != ('POST' if operation else 'GET'):
        return False
    tokens = handler.headers.get_all('X-SigFlow-Reference-UI', [])
    if not tokens:
        raise AgentError('UNAUTHENTICATED', 'native reference authorization required', http_status=401)
    if len(tokens) != 1 or '?' in handler.path:
        raise AgentError('INVALID_ARGUMENT', 'invalid native reference request', http_status=400)
    service.authorize_reference(tokens[0])
    learner = _one(handler, 'X-Learner-ID')
    if operation is None:
        if handler.headers.get_all('Transfer-Encoding') or any(
                value != '0' for value in handler.headers.get_all('Content-Length', [])):
            raise AgentError('INVALID_ARGUMENT', 'native reference state takes no body', http_status=400)
        data = service.native_reference(run_id, learner, 'status', {})
        handler._respond_data(200, data)
        return True
    body = dict(handler._read_json_body(unique_members=True))
    if set(body) != _REFERENCE_FIELDS[operation]:
        raise AgentError('INVALID_ARGUMENT', 'invalid native reference request', http_status=400)
    body['expected_version'] = _cursor(body['expected_version'])
    if 'action_id' in body:
        identifier(body['action_id'])
    data = service.native_reference(run_id, learner, operation, body)
    handler._respond_data(200 if operation == 'body' else 202, data)
    return True


def dispatch(handler,method,path):
    service=handler.state.config.teaching
    if not path.startswith(PREFIX+'/') or service is None:return False
    reference = _REFERENCE_PATH.fullmatch(path)
    if reference:
        return _dispatch_reference(handler, service, method, reference)
    learner=_one(handler,'X-Learner-ID')
    parsed=urlsplit(handler.path)
    if path==PREFIX+'/sessions' and method=='POST' and not parsed.query:
        handler._respond_data(201,service.create_session(learner,dict(handler._read_json_body()),_one(handler,'Idempotency-Key')))
        return True
    match=re.fullmatch(PREFIX+r'/sessions/(sess-[1-9][0-9]{0,18})(/runs)?',path)
    if match and not parsed.query:
        sid,route=match.groups()
        if method=='GET' and not route:
            handler._respond_data(200,service.session(sid,learner));return True
        if method=='POST' and route:
            handler._respond_data(202,service.start(sid,learner,dict(handler._read_json_body()),_one(handler,'Idempotency-Key')))
            return True
    match=re.fullmatch(PREFIX+r'/runs/(run-[1-9][0-9]{0,18})(?:/(actions|cancel|events|timeline|records))?',path)
    if match:
        rid,route=match.groups()
        if method=='GET' and route in ('events','timeline'):
            try:query=parse_qs(parsed.query,keep_blank_values=True,strict_parsing=True)
            except ValueError:raise AgentError('INVALID_ARGUMENT','invalid teaching cursor',http_status=400) from None
            if set(query)-{'after','limit'} or any(len(v)!=1 for v in query.values()):
                raise AgentError('INVALID_ARGUMENT','invalid teaching cursor',http_status=400)
            after = _cursor(query['after'][0]) if 'after' in query else (None if route=='timeline' else 0)
            limit = _cursor(query.get('limit', ['12' if route=='timeline' else '100'])[0])
            if not 1<=limit<=100:raise AgentError('INVALID_ARGUMENT','invalid teaching limit',http_status=400)
            read = service.timeline if route=='timeline' else service.events
            handler._respond_data(200,read(rid,learner,after,limit));return True
        if not parsed.query:
            if method=='GET' and route=='records':
                handler._respond_data(200,service.learning_records(rid,learner));return True
            if method=='GET' and not route:
                handler._respond_data(200,service.project(rid,learner));return True
            if method=='POST' and route=='actions':
                handler._respond_data(202,service.action(rid,learner,_action_body(handler)));return True
            if method=='POST' and route=='cancel':
                if handler._read_json_body():
                    raise AgentError('INVALID_ARGUMENT','cancel body must be empty',http_status=400)
                handler._respond_data(202,service.cancel(rid,learner));return True
    return False
