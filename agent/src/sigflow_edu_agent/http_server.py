"""Loopback HTTP server exposing the frozen ``/api/v1`` surface.

The server is intentionally tiny and stdlib-only: :mod:`http.server` for the
socket layer, :mod:`urllib.request` (through :mod:`gateway_client`) for the
single outbound call.  It binds ``127.0.0.1`` only, requires the UI bearer
token on every route except ``/health``, and renders every response with the
same envelope the SigFlow EDA Gateway uses.

Hard limits enforced here (never silently ignored):

* request bodies: 1 MiB, otherwise ``413 RESOURCE_EXHAUSTED``;
* ``selection.text``: 64 KiB, otherwise ``400 INVALID_ARGUMENT``;
* cards per run: 16, enforced by :mod:`cards`;
* sessions: 32, LRU-evicted by :mod:`session`.

No absolute local path may appear in any response.  The bootstrap tokens are
never echoed: they are only used for comparisons and outbound headers.
"""

from __future__ import annotations

import hmac
import json
import logging
import re
import threading
import time
import secrets
from dataclasses import dataclass, field
from dataclasses import replace
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any, Mapping, Optional
from urllib.parse import parse_qs, urlsplit

from .dispatch import RunDispatcher, RunRequest
from .core_bridge import TeachingCoreRuntime
from .errors import (
    AgentError,
    failure_envelope,
    success_envelope,
    validate_response_envelope,
)
from .gateway_client import GatewayClient
from .model_client import ModelClient, ModelStatus
from .rules import Selection
from .session import SessionRecord, SessionStore
from .usage import DEFAULT_USAGE_DAYS, MAX_USAGE_DAYS, UsageStore
from .util import decimal, sanitize_message, contains_absolute_path, redact
from .version import (
    AGENT_VERSION,
    LEVELS,
    MAX_CARD_BYTES,
    PROTOCOL,
    RUN_KINDS,
)

LOGGER = logging.getLogger(__name__)

MAX_BODY_BYTES: int = 1024 * 1024
MAX_RESPONSE_BYTES = 2 * 1024 * 1024
MAX_WORKERS = 16
"""Hard cap for a request body: 1 MiB, matching the EDA Gateway."""

_UNCOMMITTED_STATE_VERSION = "0"
"""Placeholder used only while building cards; commit assigns the real version."""

MAX_EVENT_PAGE: int = 500
"""Upper bound for one ``/events`` page."""

DEFAULT_EVENT_PAGE: int = 100
"""Default ``/events`` page size."""

_LOOPBACK_HOSTS: frozenset[str] = frozenset({"127.0.0.1", "localhost", "::1", "[::1]"})
LOOPBACK_BIND_ADDRESS: str = "127.0.0.1"
"""The only address the sidecar is allowed to bind."""

_SUPPORTED_METHODS: frozenset[str] = frozenset({"GET", "POST"})
"""Methods this service serves; anything else is answered with 404 NOT_FOUND."""

_ROUTE_SESSION = re.compile(r"^/api/v1/sessions/(?P<sid>[^/]+)$")
_ROUTE_RUNS = re.compile(r"^/api/v1/sessions/(?P<sid>[^/]+)/runs$")
_ROUTE_EVENTS = re.compile(r"^/api/v1/sessions/(?P<sid>[^/]+)/events$")
_ROUTE_RUN = re.compile(r"^/api/v1/runs/(?P<rid>[^/]+)$")
_ROUTE_SHUTDOWN = re.compile(r"^/api/v1/shutdown$")
_ROUTE_HEALTH = re.compile(r"^/api/v1/health$")
_ROUTE_CAPABILITIES = re.compile(r"^/api/v1/capabilities$")
_ROUTE_SESSIONS = re.compile(r"^/api/v1/sessions$")
_ROUTE_USAGE = re.compile(r"^/api/v1/usage$")
_ROUTE_BALANCE = re.compile(r"^/api/v1/balance$")


@dataclass
class ServerConfig:
    """Everything the HTTP layer needs, assembled once at startup."""

    instance_id: str
    ui_token: str
    agent_version: str = AGENT_VERSION
    host: str = "127.0.0.1"
    port: int = 0
    gateway: Optional[GatewayClient] = None
    model: Optional[ModelClient] = None
    usage: Optional[UsageStore] = None
    secrets: tuple[str, ...] = ()
    data_directory: Optional[str] = None
    stop_event: threading.Event = field(default_factory=threading.Event)
    # TEST-ONLY（见 `--selftest-fail`）：让 /health 故意报坏，用来验证宿主
    # "ready 之后必须再通过一次 health 才允许就绪"的门控。生产环境恒为 None。
    health_fault: Optional[str] = None
    teaching_core: Optional[TeachingCoreRuntime] = None
    # Production bootstrap checks current Gateway context before teaching.
    require_gateway_context: bool = False
    # Explicit opt-in extension; configured only by trusted bootstrap.
    teaching: Any = None


class EduAgentState:
    """Per-process runtime state shared by all request handlers."""

    def __init__(self, config: ServerConfig) -> None:
        self.config = config
        self.sessions = SessionStore(data_directory=config.data_directory)
        self.usage = config.usage or UsageStore(config.data_directory)
        model = config.model or ModelClient(secrets=config.secrets, usage=self.usage)
        self.model = model
        gateway = config.gateway or GatewayClient(
            "http://127.0.0.1", "", secrets=config.secrets
        )
        self.dispatcher = RunDispatcher(gateway=gateway, model=model)
        self.teaching_core = config.teaching_core
        self._counter_lock = threading.Lock()
        self._request_counter = 0

    @property
    def model_status(self) -> ModelStatus:
        """Current model availability reported by health and capabilities."""
        return self.dispatcher.model_status

    def next_ids(self) -> tuple[str, str]:
        """Allocate a ``(request_id, trace_id)`` pair for one response."""
        with self._counter_lock:
            self._request_counter += 1
            value = self._request_counter
        return "req-%d" % value, "trace-%d" % value

    def close(self) -> None:
        """Release the optional production teaching core during shutdown."""
        try:
            self.sessions.close()
        finally:
            try:
                if self.teaching_core is not None:
                    self.teaching_core.close()
            finally:
                if self.config.teaching is not None:
                    self.config.teaching.close()


class EduAgentServer(ThreadingHTTPServer):
    """Threaded HTTP server that carries the runtime state for its handlers."""

    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, address: tuple[str, int], state: EduAgentState) -> None:
        self.state = state
        self._slots = threading.BoundedSemaphore(MAX_WORKERS)
        super().__init__(address, EduAgentRequestHandler)

    def get_request(self):
        sock, address = super().get_request()
        sock.settimeout(40)
        return sock, address

    def process_request(self, request, client_address):
        if not self._slots.acquire(blocking=False):
            request.close()
            return
        try:
            super().process_request(request, client_address)
        except BaseException:
            self._slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self._slots.release()


class EduAgentRequestHandler(BaseHTTPRequestHandler):
    """One request handler: routing, auth, limits and envelope rendering."""

    server_version = "SigFlowEduAgent/" + AGENT_VERSION
    sys_version = ""
    protocol_version = "HTTP/1.1"

    # -- plumbing ---------------------------------------------------------

    @property
    def state(self) -> EduAgentState:
        """Runtime state attached to the owning server."""
        return self.server.state  # type: ignore[attr-defined]

    def log_message(self, format: str, *args: Any) -> None:
        """Route the access log through :mod:`logging` with token redaction."""
        message = sanitize_message(format % args, self.state.config.secrets)
        LOGGER.info("%s", message)

    def log_error(self, format: str, *args: Any) -> None:
        """Route the error log through :mod:`logging` with token redaction."""
        message = sanitize_message(format % args, self.state.config.secrets)
        LOGGER.warning("%s", message)

    def _send_json(self, status: int, payload: Mapping[str, Any]) -> None:
        """Serialize and send one JSON response."""
        validate_response_envelope(payload, status)
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        # Last-line defence: untrusted rule/model/report strings must not echo
        # bootstrap credentials or local paths, even through optional fields.
        rendered = body.decode("utf-8")
        if contains_absolute_path(rendered) or redact(rendered, self.state.config.secrets) != rendered:
            status = 503
            request_id, trace_id = self.state.next_ids()
            payload = failure_envelope(
                request_id,
                trace_id,
                "SERVICE_UNAVAILABLE",
                "response rejected by privacy boundary",
                http_status=status,
            )
            validate_response_envelope(payload, status)
            body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        if len(body) > MAX_RESPONSE_BYTES:
            status = 429
            request_id, trace_id = self.state.next_ids()
            payload = failure_envelope(
                request_id,
                trace_id,
                "RESOURCE_EXHAUSTED",
                "response exceeds 2 MiB",
                http_status=status,
            )
            validate_response_envelope(payload, status)
            body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.close_connection = True
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def _respond_data(self, status: int, data: Any) -> None:
        """Send a success envelope."""
        request_id, trace_id = self.state.next_ids()
        self._send_json(status, success_envelope(request_id, trace_id, data))

    def _respond_error(self, error: AgentError) -> None:
        """Send a failure envelope for an :class:`AgentError`."""
        request_id, trace_id = self.state.next_ids()
        message = sanitize_message(error.message, self.state.config.secrets)
        self._send_json(
            error.http_status,
            failure_envelope(
                request_id,
                trace_id,
                error.code,
                message,
                http_status=error.http_status,
            ),
        )

    def _fail(
        self,
        code: str,
        message: str,
        status: int,
        retryable: bool = False,
    ) -> None:
        """Send a failure envelope built from raw parts."""
        self._respond_error(AgentError(code, message, retryable, status))

    # -- dispatch ---------------------------------------------------------

    def do_GET(self) -> None:  # noqa: N802 - http.server API
        """Handle a GET request."""
        self._dispatch("GET")

    def do_POST(self) -> None:  # noqa: N802 - http.server API
        """Handle a POST request."""
        self._dispatch("POST")

    def do_PUT(self) -> None:  # noqa: N802 - http.server API
        """Reject unsupported methods with 404 NOT_FOUND."""
        self._dispatch("PUT")

    def do_DELETE(self) -> None:  # noqa: N802 - http.server API
        """Reject unsupported methods with 404 NOT_FOUND."""
        self._dispatch("DELETE")

    def do_PATCH(self) -> None:  # noqa: N802 - http.server API
        """Reject unsupported methods with 404 NOT_FOUND."""
        self._dispatch("PATCH")

    def do_HEAD(self) -> None:  # noqa: N802 - http.server API
        """Reject HEAD with 404 NOT_FOUND, like any other unsupported method."""
        self._dispatch("HEAD")

    def do_OPTIONS(self) -> None:  # noqa: N802 - http.server API
        """Reject OPTIONS; this service never enables wildcard CORS."""
        self._dispatch("OPTIONS")

    def _dispatch(self, method: str) -> None:
        """Run boundary checks, authentication and route matching."""
        self._request_body_consumed = False
        try:
            self._check_host()
            self._check_origin()
            path = urlsplit(self.path).path
            if method == "GET" and _ROUTE_HEALTH.match(path):
                self._handle_health()
                return
            if method not in _SUPPORTED_METHODS:
                # An unsupported method is a routing fact, not an auth fact, and
                # the contract asks for 404 NOT_FOUND either way.
                self._fail("NOT_FOUND", "status 404", 404)
                return
            self._check_auth()
            if self.state.config.teaching is not None:
                from .teaching_routes import dispatch
                if dispatch(self, method, path):
                    return
            if method == "GET" and _ROUTE_CAPABILITIES.match(path):
                self._handle_capabilities()
                return
            if method == "GET" and _ROUTE_USAGE.match(path):
                self._handle_usage()
                return
            if method == "GET" and _ROUTE_BALANCE.match(path):
                self._handle_balance()
                return
            if method == "POST" and _ROUTE_SESSIONS.match(path):
                self._handle_create_session()
                return
            match = _ROUTE_RUNS.match(path)
            if method == "POST" and match:
                self._handle_create_run(match.group("sid"))
                return
            match = _ROUTE_EVENTS.match(path)
            if method == "GET" and match:
                self._handle_events(match.group("sid"))
                return
            match = _ROUTE_SESSION.match(path)
            if method == "GET" and match:
                self._handle_session(match.group("sid"))
                return
            match = _ROUTE_RUN.match(path)
            if method == "GET" and match:
                self._handle_run(match.group("rid"))
                return
            if method == "POST" and _ROUTE_SHUTDOWN.match(path):
                self._handle_shutdown()
                return
            self._fail("NOT_FOUND", "status 404", 404)
        except AgentError as error:
            self._drain_unread_body()
            self._respond_error(error)
        except OSError:
            self._drain_unread_body()
            LOGGER.exception("handler persistence or transport failure")
            self._fail("SERVICE_UNAVAILABLE", "local persistence or transport unavailable", 503, True)
        except Exception as exc:  # pragma: no cover - defensive boundary
            self._drain_unread_body()
            LOGGER.exception("unhandled handler failure")
            self._fail(
                "INVALID_ARGUMENT",
                "internal error: %s" % type(exc).__name__,
                500,
            )

    # -- boundary and auth ------------------------------------------------

    def _check_host(self) -> None:
        """Reject a non-loopback Host header with 403 POLICY_DENIED."""
        if len(self.headers.get_all("Host", [])) != 1:
            raise AgentError(
                "POLICY_DENIED",
                "Host header must be present exactly once",
                http_status=403,
            )
        raw = self.headers.get("Host", "")
        try:
            parts = urlsplit("http://" + raw)
            valid = ((parts.hostname or "").lower() in _LOOPBACK_HOSTS and not parts.username
                     and not parts.password and not parts.path and not parts.query
                     and not parts.fragment and (parts.port is None or 0 < parts.port < 65536))
        except ValueError:
            valid = False
        if not valid:
            raise AgentError(
                "POLICY_DENIED",
                "Host header must be loopback",
                http_status=403,
            )

    def _check_origin(self) -> None:
        """AD-04: reject a non-loopback ``Origin`` header with 403 POLICY_DENIED.

        A browser page on another origin must not be able to drive this service even
        if it somehow learned the token.  An absent Origin (a native client such as
        SigFlow itself) is allowed, matching the Gateway's boundary rule.
        """
        if len(self.headers.get_all("Origin", [])) > 1:
            raise AgentError(
                "POLICY_DENIED", "Origin header must be present at most once", http_status=403
            )
        origin = self.headers.get("Origin", "").strip()
        if not origin:
            return
        if origin.lower() == "null":
            raise AgentError(
                "POLICY_DENIED", "Origin header must be loopback", http_status=403
            )
        try:
            parts = urlsplit(origin)
        except ValueError:
            raise AgentError(
                "POLICY_DENIED", "Origin header must be loopback", http_status=403
            )
        hostname = (parts.hostname or "").lower()
        try:
            valid_port = parts.port is None or 0 < parts.port < 65536
        except ValueError:
            valid_port = False
        if (parts.scheme not in ("http", "https") or hostname not in _LOOPBACK_HOSTS
                or not valid_port or parts.username or parts.password
                or parts.path or parts.query or parts.fragment):
            raise AgentError(
                "POLICY_DENIED", "Origin header must be loopback", http_status=403
            )

    def _check_auth(self) -> None:
        """Require ``Authorization: Bearer <ui_token>`` on every non-health route."""
        if len(self.headers.get_all("Authorization", [])) != 1:
            raise AgentError(
                "UNAUTHENTICATED",
                "missing or invalid bearer token",
                http_status=401,
            )
        header = self.headers.get("Authorization", "")
        scheme, _, token = header.partition(" ")
        expected = self.state.config.ui_token
        if not expected:
            raise AgentError(
                "UNAUTHENTICATED",
                "this instance has no UI token configured",
                http_status=401,
            )
        if scheme.lower() != "bearer" or not token:
            raise AgentError(
                "UNAUTHENTICATED",
                "missing or invalid bearer token",
                http_status=401,
            )
        if not hmac.compare_digest(token.encode("utf-8"), expected.encode("utf-8")):
            raise AgentError(
                "UNAUTHENTICATED",
                "missing or invalid bearer token",
                http_status=401,
            )

    # -- body helpers -----------------------------------------------------

    def _read_json_body(self, *, unique_members: bool = False) -> Mapping[str, Any]:
        """Read, size-check, parse and type-check a JSON object body.

        ``unique_members`` rejects duplicate object keys instead of letting the
        last value win, which keeps signed/critical reference payloads
        unambiguous.
        """
        if self.headers.get("Transfer-Encoding"):
            raise AgentError("INVALID_ARGUMENT", "Transfer-Encoding is unsupported", http_status=400)
        if len(self.headers.get_all("Content-Length", [])) > 1:
            raise AgentError("INVALID_ARGUMENT", "duplicate Content-Length", http_status=400)
        raw_length = self.headers.get("Content-Length", "0")
        try:
            length = int(raw_length)
        except ValueError:
            raise AgentError("INVALID_ARGUMENT", "invalid Content-Length", http_status=400)
        if length < 0:
            raise AgentError("INVALID_ARGUMENT", "invalid Content-Length", http_status=400)
        if length > MAX_BODY_BYTES:
            self._drain(length)
            self._request_body_consumed = True
            # Drain what the client already sent before answering: closing a
            # socket with unread request bytes can trigger an RST that destroys
            # the 413 response on the client side.
            raise AgentError(
                "RESOURCE_EXHAUSTED",
                "request body exceeds %d bytes" % MAX_BODY_BYTES,
                http_status=413,
            )
        body = self.rfile.read(length) if length else b""
        self._request_body_consumed = True
        if length and self.headers.get("Content-Type", "").split(";", 1)[0].strip() != "application/json":
            raise AgentError("INVALID_ARGUMENT", "Content-Type must be application/json", http_status=415)
        if len(body) != length:
            raise AgentError("INVALID_ARGUMENT", "incomplete request body", http_status=400)
        if not body:
            return {}
        try:
            if unique_members:
                def _pairs(items):
                    result = {}
                    for key, value in items:
                        if key in result:
                            raise ValueError("duplicate JSON member")
                        result[key] = value
                    return result
                decoded = json.loads(
                    body.decode("utf-8"),
                    object_pairs_hook=_pairs,
                    parse_constant=lambda value: (_ for _ in ()).throw(ValueError(value)),
                )
            else:
                decoded = json.loads(body.decode("utf-8"), parse_constant=lambda value: (_ for _ in ()).throw(ValueError(value)))
        except (ValueError, UnicodeDecodeError, RecursionError):
            raise AgentError("INVALID_ARGUMENT", "request body is not valid JSON", http_status=400)
        if not isinstance(decoded, Mapping):
            raise AgentError(
                "INVALID_ARGUMENT",
                "request body must be a JSON object",
                http_status=400,
            )
        return decoded

    def _drain_unread_body(self) -> None:
        """Best-effort consume a present body so an error response is not reset.

        Host, Origin and authentication checks intentionally run before JSON
        parsing.  A client may already have sent a POST body by the time one of
        those checks rejects the request.  Closing a socket with unread bytes can
        turn the intended 401/403 into a connection reset on some platforms.
        """
        if getattr(self, "_request_body_consumed", True):
            return
        if self.headers.get("Transfer-Encoding"):
            return
        lengths = self.headers.get_all("Content-Length", [])
        if len(lengths) != 1:
            return
        try:
            length = int(lengths[0])
        except ValueError:
            return
        if length < 0:
            return
        self._drain(length)
        self._request_body_consumed = True

    def _drain(self, length: int, chunk: int = 65536) -> None:
        """Consume an over-sized body (up to 8 MiB) so the response can be read."""
        remaining = min(length, 8 * MAX_BODY_BYTES)
        deadline = time.monotonic() + 0.25
        self.connection.settimeout(0.05)
        try:
            while remaining > 0 and time.monotonic() < deadline:
                data = self.rfile.read1(min(chunk, remaining))
                if not data:
                    break
                remaining -= len(data)
        except (OSError, TimeoutError):
            pass
        finally:
            self.connection.settimeout(40)

    def _query(self) -> Mapping[str, list[str]]:
        """Return the parsed query string of the current request."""
        return parse_qs(urlsplit(self.path).query)

    # -- routes -----------------------------------------------------------

    def _handle_health(self) -> None:
        """``GET /api/v1/health`` — the only route that accepts an absent token."""
        fault = self.state.config.health_fault
        if fault == "bad-health":
            # TEST-ONLY：进程写出了合法 ready，但服务实际不可用。
            self._fail(
                "SERVICE_UNAVAILABLE",
                "selftest: health is intentionally broken",
                HTTPStatus.SERVICE_UNAVAILABLE,
                True,
            )
            return
        status = self.state.model_status
        self._respond_data(
            HTTPStatus.OK,
            {
                # TEST-ONLY：bad-health-protocol 用错误协议回答 200，验证宿主会拒绝。
                "protocol": "edu.api.v0" if fault == "bad-health-protocol" else PROTOCOL,
                "agent_version": self.state.config.agent_version,
                "instance_id": self.state.config.instance_id,
                "ready": True,
                "model": status.to_wire(),
            },
        )

    def _handle_capabilities(self) -> None:
        """``GET /api/v1/capabilities`` — modes, capability readiness and model state."""
        status = self.state.model_status
        teaching = {}
        if self.state.config.teaching is not None:
            from .teaching_routes import capabilities as teaching_capabilities
            teaching['teaching'] = teaching_capabilities(self.state.config.teaching)
        modes = [
            {
                "id": level,
                "available": level != "L4",
                "reason": (
                    "L4 参考解需要策略允许并经过两次明确操作；本服务只提供要点清单，不代写工程文件。"
                    if level == "L4"
                    else "该难度由确定性规则引擎提供，无需模型 Key。"
                ),
            }
            for level in LEVELS
        ]
        capabilities = [
            {
                "name": "edu.rules.diagnose",
                "ready": True,
                "reason": "确定性规则引擎随服务启动即可用。",
                "plugin_version": self.state.config.agent_version,
            },
            {
                "name": "edu.report.review",
                "ready": True,
                "reason": "需要 EDA Gateway 可达；不可达时本次运行失败并明确报错。",
                "plugin_version": self.state.config.agent_version,
            },
            {
                "name": "edu.plan.propose",
                "ready": True,
                "reason": "只生成计划卡片，不持有执行权限。",
                "plugin_version": self.state.config.agent_version,
            },
            {
                "name": "edu.model.explain",
                "ready": status.available,
                "reason": status.reason,
                "plugin_version": None if not status.available else self.state.config.agent_version,
            },
            {
                "name": "edu.reference.l4",
                "ready": False,
                "reason": "native 双确认、审校参考材料、版本绑定 receipt 和正式教学动作尚未同时具备。",
                "plugin_version": None,
                "disabled": True,
            },
        ]
        coverage = [
            {"id": "eda.synth", "status": "gateway_dependent", "enabled": True,
             "requires": ["gateway_plugin", "immutable_snapshot", "grant"]},
            {"id": "eda.sim.build", "status": "gateway_dependent", "enabled": True,
             "requires": ["gateway_plugin", "immutable_snapshot", "grant"]},
            {"id": "eda.sim.run", "status": "gateway_dependent", "enabled": True,
             "requires": ["successful_build", "immutable_snapshot", "grant"]},
            {"id": "edu.rules.diagnose", "status": "ready", "enabled": True,
             "requires": ["engineering_evidence"]},
            {"id": "edu.report.review", "status": "gateway_dependent", "enabled": True,
             "requires": ["trusted_report"]},
            {"id": "edu.course.rag", "status": "unavailable", "enabled": False,
             "requires": ["course_database", "retrieval_budget"]},
            {"id": "edu.prediction", "status": "unavailable", "enabled": False,
             "requires": ["whole_signals_v1", "explicit_expectation"]},
            {"id": "edu.reference.l4", "status": "disabled", "enabled": False,
             "requires": ["native_dual_confirmation", "reviewed_reference",
                          "version_bound_receipt", "formal_teaching_action"]},
            {"id": "eda.pnr", "status": "unavailable", "enabled": False,
             "requires": ["native_confirmation", "toolchain", "hardware_acceptance"]},
            {"id": "eda.pack", "status": "unavailable", "enabled": False,
             "requires": ["native_confirmation", "toolchain", "hardware_acceptance"]},
            {"id": "eda.flash", "status": "unavailable", "enabled": False,
             "requires": ["native_confirmation", "board_target", "hardware_acceptance"]},
            {"id": "eda.debug", "status": "unavailable", "enabled": False,
             "requires": ["native_confirmation", "debug_probe", "hardware_acceptance"]},
            {"id": "eda.patch", "status": "unavailable", "enabled": False,
             "requires": ["reviewed_patch", "native_confirmation", "rollback"]},
        ]
        core = self.state.teaching_core
        if core and core.available:
            course = next(item for item in coverage if item["id"] == "edu.course.rag")
            readiness = core.course_readiness
            course.update(
                status=readiness.get("retrieval", "unavailable"),
                enabled=readiness.get("database") in ("ready", "fixture"),
                reason=readiness.get("reason", "course_unavailable"),
                scope="teaching_core",
            )
            prediction = next(item for item in coverage if item["id"] == "edu.prediction")
            prediction_state = next((item for item in core.capability_coverage
                                     if item.get("id") == "edu.prediction"), None)
            if isinstance(prediction_state, Mapping):
                prediction.update({key: prediction_state[key]
                                   for key in ("status", "enabled", "reason")
                                   if key in prediction_state}, scope="teaching_core")
        self._respond_data(
            HTTPStatus.OK,
            {
                "protocol": PROTOCOL,
                "agent_version": self.state.config.agent_version,
                "modes": modes,
                "extensions": [],
                **teaching,
                "capabilities": capabilities,
                "model": status.to_wire(),
                "course": {
                    "available": False,
                    "reason": "edu.api.v1 不提供课程库，course_refs 恒为空数组。",
                },
                "teaching_core": {
                    "available": bool(core and core.available),
                    "version": core.package_version if core and core.available else None,
                    "reason": core.reason if core else "optional_core_not_configured",
                    "model": core.model_readiness if core and core.available else None,
                    "course": core.course_readiness if core and core.available else None,
                    "capability_coverage": list(core.capability_coverage) if core and core.available else [],
                },
                "capability_coverage": coverage,
                "execution": {
                    "can_run_eda": False,
                    "note": "v1 runs 不执行 EDA，也不持有工程执行权限。执行需凭 UI 签发的 grant。",
                },
            },
        )

    def _handle_usage(self) -> None:
        """``GET /api/v1/usage`` — local token accounting only (never dials out)."""
        values = self._query().get("days")
        days = DEFAULT_USAGE_DAYS
        if values is not None:
            if len(values) != 1 or not values[0].isdigit():
                self._fail(
                    "INVALID_ARGUMENT",
                    "days must be one integer between 1 and %d" % MAX_USAGE_DAYS,
                    HTTPStatus.BAD_REQUEST,
                )
                return
            days = int(values[0])
            if days < 1 or days > MAX_USAGE_DAYS:
                self._fail(
                    "INVALID_ARGUMENT",
                    "days must be one integer between 1 and %d" % MAX_USAGE_DAYS,
                    HTTPStatus.BAD_REQUEST,
                )
                return
        self._respond_data(HTTPStatus.OK, self.state.usage.summarize(days=days))

    def _handle_balance(self) -> None:
        """``GET /api/v1/balance`` — normalized DeepSeek balance, no raw body."""
        self._respond_data(HTTPStatus.OK, self.state.model.fetch_balance())

    def _handle_create_session(self) -> None:
        """``POST /api/v1/sessions``."""
        body = self._read_json_body()
        project_id = body.get("project_id")
        revision = body.get("revision")
        if not isinstance(project_id, str) or not project_id.strip():
            raise AgentError("INVALID_ARGUMENT", "project_id must be a non-empty string", http_status=400)
        if not isinstance(revision, str) or not revision.strip():
            raise AgentError("INVALID_ARGUMENT", "revision must be a non-empty string", http_status=400)
        if not re.fullmatch(r"[A-Za-z0-9_-]{1,256}", project_id) or len(revision) > 256:
            raise AgentError("INVALID_ARGUMENT", "project/revision identifier exceeds bounds", http_status=400)
        top = body.get("top")
        target = body.get("target")
        if (top is not None and (not isinstance(top, str) or len(top) > 256)) or len(json.dumps(target).encode()) > 8192:
            raise AgentError("INVALID_ARGUMENT", "top/target exceeds bounds", http_status=400)
        locale = body.get("locale") or "zh-CN"
        if not isinstance(locale, str):
            locale = "zh-CN"
        session = self.state.sessions.create_session(
            project_id=project_id,
            revision=revision,
            top=top if isinstance(top, str) else "",
            target=target if target is not None else {},
            locale=locale,
        )
        self.state.sessions.append_event(
            session,
            "session/created",
            {"project_id": project_id, "revision": revision},
        )
        self._respond_data(
            HTTPStatus.CREATED,
            {
                "session_id": session.session_id,
                "project_id": session.project_id,
                "revision": session.revision,
                "state_version": "1",
                "created_at": session.created_at,
                "workspace_id": session.workspace_id,
                "learner_id": session.learner_id,
                "status": session.status,
                "read_only": session.read_only,
                "recovery_required": session.recovery_required,
            },
        )

    def _handle_session(self, session_id: str) -> None:
        """``GET /api/v1/sessions/{sid}``."""
        view = self.state.sessions.get_session_view(session_id)
        if view is None:
            raise AgentError("NOT_FOUND", "unknown session", http_status=404)
        self._respond_data(HTTPStatus.OK, view)

    def _handle_run(self, run_id: str) -> None:
        """``GET /api/v1/runs/{rid}``."""
        view = self.state.sessions.get_run_view(run_id)
        if view is None:
            raise AgentError("NOT_FOUND", "unknown run", http_status=404)
        self._respond_data(HTTPStatus.OK, view)

    def _handle_create_run(self, session_id: str) -> None:
        """``POST /api/v1/sessions/{sid}/runs``."""
        body = self._read_json_body()
        with self.state.sessions.lease(session_id) as session:
            self._execute_run(session, body)

    def _execute_run(self, session: SessionRecord, body: Mapping[str, Any]) -> None:
        request = self._parse_run_request(session, body)
        # The HTTP caller supplies only a question and a hint about its
        # selection.  Before dispatch, bind the run to the Gateway's current
        # project/revision, capabilities and read-only evidence.  The model
        # (and the caller) never gets to choose project_id/revision/source_id.
        trusted_selection, gateway_capabilities = self._gateway_selection(session, request.selection)
        request = replace(
            request,
            selection=trusted_selection,
            gateway_capabilities=gateway_capabilities,
        )
        # Final state_version assignment belongs to the locked commit.  Card
        # builders need a syntactically valid placeholder, but no caller may
        # predict the committed counter while the run is still in flight.
        outcome = self.state.dispatcher.dispatch(request, _UNCOMMITTED_STATE_VERSION)
        if outcome.error_code:
            run = self.state.sessions.commit_run(
                session=session,
                kind=request.kind,
                level=request.level,
                state=outcome.state,
                cards=[],
                omitted=[],
                model_used=False,
                error_code=outcome.error_code,
                error_message=outcome.error_message,
            )
            raise AgentError(
                outcome.error_code,
                outcome.error_message or "run failed",
                http_status=_status_for(outcome.error_code),
                retryable=outcome.error_code in ("GATEWAY_UNAVAILABLE", "SERVICE_UNAVAILABLE"),
            )
        run = self.state.sessions.commit_run(
            session=session,
            kind=request.kind,
            level=request.level,
            state=outcome.state,
            cards=outcome.cards,
            omitted=outcome.omitted,
            model_used=outcome.model_used,
        )
        self._respond_data(
            HTTPStatus.CREATED,
            {
                "run_id": run.run_id,
                "session_id": run.session_id,
                "state": run.state,
                "state_version": decimal(run.state_version),
                "cards": run.cards,
                "omitted": run.omitted,
                "model_used": run.model_used,
            },
        )

    def _gateway_selection(
        self, session: SessionRecord, submitted: Selection
    ) -> tuple[Selection, tuple[Mapping[str, Any], ...]]:
        """Resolve the run's evidence from Gateway-owned project state.

        When ``require_gateway_context`` is enabled, any unavailable or stale
        Gateway evidence fails closed.  The compatibility fixture mode keeps
        the historical rule-only tests working when its stub only implements
        the report endpoint; production never uses that fallback.
        """
        gateway = self.state.dispatcher.gateway
        if gateway is None or gateway.blocked:
            if self.state.config.require_gateway_context:
                raise AgentError(
                    "GATEWAY_UNAVAILABLE",
                    "trusted Gateway context is unavailable",
                    http_status=503,
                    retryable=True,
                )
            return submitted, None

        state = gateway.project(session.project_id, "state")
        if not state.ok or not isinstance(state.report, Mapping):
            return self._gateway_context_failure(state.code, state.message, submitted), None
        state_data = state.report
        if state_data.get("project_id") != session.project_id:
            return self._gateway_context_failure(
                "STALE_REVISION", "Gateway project binding does not match the session", submitted
            ), None
        project_context = state_data.get("context")
        capabilities = state_data.get("capabilities")
        if not isinstance(project_context, Mapping) or not isinstance(capabilities, list):
            return self._gateway_context_failure(
                "GATEWAY_UNAVAILABLE", "Gateway state omitted project context or capabilities", submitted
            ), None
        gateway_revision = project_context.get("revision")
        if gateway_revision != session.revision:
            return self._gateway_context_failure(
                "STALE_REVISION", "session revision is not the current Gateway revision", submitted
            ), None

        context = gateway.context_query(
            session.project_id,
            {
                "revision": session.revision,
                "needs": ["selection", "design", "buffer"],
                "max_bytes": 64 * 1024,
            },
        )
        if not context.ok or not isinstance(context.report, Mapping):
            return self._gateway_context_failure(context.code, context.message, submitted), None
        context_data = context.report
        if (context_data.get("project_id") != session.project_id or
                context_data.get("revision") != session.revision):
            return self._gateway_context_failure(
                "STALE_REVISION", "Gateway evidence is bound to another project revision", submitted
            ), None
        selection_data = context_data.get("selection")
        if not isinstance(selection_data, Mapping):
            return self._gateway_context_failure(
                "NOT_FOUND", "Gateway has no current selection context", submitted
            ), None
        if selection_data.get("revision") != session.revision:
            return self._gateway_context_failure(
                "STALE_REVISION", "selection context revision is stale", submitted
            ), None
        selected = selection_data.get("selected_node_ids")
        selected_node = next(
            (value for value in selected if isinstance(value, str) and value)
            if isinstance(selected, list) else (),
            None,
        )
        dirty = selection_data.get("dirty") is True

        # Unsaved text is explicitly explanation-only.  A clean source is
        # fetched again through the bounded Gateway source route, so its hash
        # and revision are checked by Core immediately before teaching.
        buffer_excerpts = context_data.get("buffer_excerpts")
        if dirty and isinstance(buffer_excerpts, list):
            excerpt = next(
                (item for item in buffer_excerpts
                 if isinstance(item, Mapping) and isinstance(item.get("text"), str)),
                None,
            )
            if excerpt is not None:
                return Selection(
                    text=str(excerpt.get("text", "")),
                    node_id=selected_node,
                    start_line=_bounded_line(excerpt.get("start_line")),
                    end_line=_bounded_line(excerpt.get("end_line")),
                ), tuple(capabilities)

        source_refs = selection_data.get("source_refs")
        if isinstance(source_refs, list):
            ref = next(
                (item for item in source_refs
                 if isinstance(item, Mapping) and isinstance(item.get("source_id"), str)),
                None,
            )
            if ref is not None:
                source_id = str(ref["source_id"])
                start_line = max(1, _bounded_line(ref.get("start_line")) or 1)
                end_line = max(start_line, _bounded_line(ref.get("end_line")) or start_line)
                source = gateway.source(session.project_id, source_id, start_line, end_line)
                if not source.ok or not isinstance(source.report, Mapping):
                    return self._gateway_context_failure(source.code, source.message, submitted), None
                source_data = source.report
                if (source_data.get("project_id") != session.project_id or
                        source_data.get("revision") != session.revision or
                        source_data.get("source_id") != source_id or
                        not isinstance(source_data.get("text"), str)):
                    return self._gateway_context_failure(
                        "STALE_REVISION", "Gateway source evidence failed its binding checks", submitted
                    ), None
                return Selection(
                    text=str(source_data["text"]),
                    node_id=selected_node,
                    source_id=source_id,
                    start_line=_bounded_line(source_data.get("start_line")) or start_line,
                    end_line=_bounded_line(source_data.get("end_line")) or end_line,
                ), tuple(capabilities)

        # A valid project binding with no text is still a trusted empty
        # selection.  It prevents the request body from smuggling arbitrary
        # source text into the rule engine.
        return Selection(text="", node_id=selected_node), tuple(capabilities)

    def _gateway_context_failure(
        self, code: Optional[str], message: str, submitted: Selection
    ) -> Selection:
        """Fail closed in production, or retain fixture compatibility."""
        if not self.state.config.require_gateway_context:
            return submitted
        normalized = code or "GATEWAY_UNAVAILABLE"
        if normalized not in {
            "NOT_FOUND", "STALE_REVISION", "ARTIFACT_EXPIRED",
            "GATEWAY_UNAVAILABLE", "RESOURCE_EXHAUSTED", "CAPABILITY_UNAVAILABLE",
        }:
            normalized = "GATEWAY_UNAVAILABLE"
        raise AgentError(
            normalized,
            message or "trusted Gateway context is unavailable",
            http_status=_status_for(normalized),
            retryable=normalized in {"GATEWAY_UNAVAILABLE", "RESOURCE_EXHAUSTED"},
        )

    def _handle_events(self, session_id: str) -> None:
        """``GET /api/v1/sessions/{sid}/events?after=<seq>``."""
        session = self._require_session(session_id)
        query = self._query()
        if "wait_ms" in query:
            raise AgentError(
                "INVALID_ARGUMENT",
                "interface A does not support long polling or wait_ms",
                http_status=400,
            )
        raw_after = query.get("after", [None])[0]
        cursor: Optional[int] = None
        if raw_after not in (None, ""):
            if not re.fullmatch(r"[0-9]{1,20}", str(raw_after)) or int(raw_after) > 2**64 - 1:
                raise AgentError(
                    "INVALID_ARGUMENT",
                    "after must be a decimal cursor",
                    http_status=400,
                )
            cursor = int(raw_after)
        events, high, oldest = self.state.sessions.read_events(session, cursor)
        if events is None:
            raise AgentError(
                "CURSOR_EXPIRED",
                "cursor is outside the retained window; reload the session snapshot "
                "and subscribe again from oldest_sequence",
                http_status=410,
            )
        self._respond_data(
            HTTPStatus.OK,
            {
                "events": events,
                "high_watermark": decimal(high),
                "oldest_sequence": decimal(oldest),
                "next_after": events[-1]["sequence"] if events else decimal(cursor or 0),
                "has_more": bool(events and int(events[-1]["sequence"]) < high),
            },
        )

    def _handle_shutdown(self) -> None:
        """``POST /api/v1/shutdown`` — acknowledge, then stop serving."""
        self._respond_data(HTTPStatus.ACCEPTED, {"state": "shutting_down"})
        self.state.config.stop_event.set()

    # -- request parsing --------------------------------------------------

    def _require_session(self, session_id: str) -> SessionRecord:
        """Return a session or raise ``404 NOT_FOUND``."""
        session = self.state.sessions.get_session(session_id)
        if session is None:
            raise AgentError("NOT_FOUND", "unknown session", http_status=404)
        return session

    def _parse_run_request(
        self,
        session: SessionRecord,
        body: Mapping[str, Any],
    ) -> RunRequest:
        """Validate a run body into a :class:`RunRequest`."""
        kind = body.get("kind")
        if not isinstance(kind, str) or kind not in RUN_KINDS:
            raise AgentError(
                "INVALID_ARGUMENT",
                "kind must be one of %s" % ", ".join(RUN_KINDS),
                http_status=400,
            )
        level = body.get("level", "L1")
        if not isinstance(level, str) or level not in LEVELS:
            raise AgentError(
                "INVALID_ARGUMENT",
                "level must be one of %s" % ", ".join(LEVELS),
                http_status=400,
            )
        if level == "L4":
            # A base /runs request has no trusted confirmation object.  Refuse
            # before parsing selection/job/kind-specific fields so the policy
            # answer is exactly the same 403 regardless of those values.
            raise AgentError(
                "POLICY_DENIED",
                "L4 参考解必须经过可信两步确认；more 不构成授权。请使用受支持的教学动作。",
                http_status=403,
            )
        more = body.get("more", False)
        if not isinstance(more, bool):
            raise AgentError("INVALID_ARGUMENT", "more must be a boolean", http_status=400)

        job_id = body.get("job_id")
        if job_id is not None and not isinstance(job_id, str):
            raise AgentError("INVALID_ARGUMENT", "job_id must be a string", http_status=400)

        selection = self._parse_selection(body.get("selection"))
        question = body.get("question", "")
        if not isinstance(question, str):
            raise AgentError("INVALID_ARGUMENT", "question must be a string", http_status=400)
        try:
            question_size = len(question.encode("utf-8"))
        except UnicodeEncodeError:
            raise AgentError("INVALID_ARGUMENT", "question must be valid Unicode", http_status=400)
        if question_size > MAX_CARD_BYTES:
            raise AgentError("INVALID_ARGUMENT", "question exceeds %d bytes" % MAX_CARD_BYTES, http_status=400)

        if kind == "report_review" and not (job_id or "").strip():
            raise AgentError(
                "INVALID_ARGUMENT",
                "kind=report_review requires job_id",
                http_status=400,
            )
        return RunRequest(
            kind=kind,
            level=level,
            selection=selection,
            job_id=(job_id or "").strip() or None,
            more=more,
            top=session.top,
            revision=session.revision,
            project_id=session.project_id,
            question=question,
        )

    def _parse_selection(self, raw: Any) -> Selection:
        """Validate and bound the ``selection`` object."""
        if raw is None:
            return Selection(text="")
        if not isinstance(raw, Mapping):
            raise AgentError("INVALID_ARGUMENT", "selection must be an object or null", http_status=400)
        text = raw.get("text") or ""
        if not isinstance(text, str):
            raise AgentError("INVALID_ARGUMENT", "selection.text must be a string", http_status=400)
        try:
            text_size = len(text.encode("utf-8"))
        except UnicodeEncodeError:
            raise AgentError(
                "INVALID_ARGUMENT",
                "selection.text must be valid Unicode",
                http_status=400,
            )
        if text_size > MAX_CARD_BYTES:
            raise AgentError(
                "INVALID_ARGUMENT",
                "selection.text exceeds %d bytes" % MAX_CARD_BYTES,
                http_status=400,
            )
        node_id = raw.get("node_id")
        source_id = raw.get("source_id")
        for name, value in (("node_id", node_id), ("source_id", source_id)):
            if value is not None and not isinstance(value, str):
                raise AgentError(
                    "INVALID_ARGUMENT",
                    "selection.%s must be a string" % name,
                    http_status=400,
                )
        start_line = _optional_int(raw.get("start_line"), "selection.start_line")
        end_line = _optional_int(raw.get("end_line"), "selection.end_line")
        if (start_line is not None and end_line is not None and end_line < start_line):
            raise AgentError("INVALID_ARGUMENT", "end_line precedes start_line", http_status=400)
        for value in (node_id, source_id):
            if value is not None and (len(value) > 256 or not re.fullmatch(r"[A-Za-z0-9_-]+", value)):
                raise AgentError("INVALID_ARGUMENT", "invalid evidence identifier", http_status=400)
        return Selection(
            text=text,
            node_id=node_id,
            source_id=source_id,
            start_line=start_line,
            end_line=end_line,
        )


def _optional_int(value: Any, field_name: str) -> Optional[int]:
    """Validate an optional non-negative integer field."""
    if value is None:
        return None
    if isinstance(value, bool) or not isinstance(value, int):
        raise AgentError("INVALID_ARGUMENT", "%s must be an integer" % field_name, http_status=400)
    if value < 0:
        raise AgentError("INVALID_ARGUMENT", "%s must be non-negative" % field_name, http_status=400)
    return value


def _bounded_line(value: Any) -> Optional[int]:
    """Return a safe 1-based line number from Gateway JSON, if present."""
    if isinstance(value, bool) or not isinstance(value, int) or value < 1:
        return None
    return min(value, 2**64 - 1)


def _status_for(code: str) -> int:
    """Map a frozen error code to the HTTP status used on the wire."""
    if code == "NOT_FOUND":
        return 404
    if code == "UNAUTHENTICATED":
        return 401
    if code in ("POLICY_DENIED", "CAPABILITY_UNAVAILABLE"):
        return 403
    if code == "RESOURCE_EXHAUSTED":
        return 413
    if code in ("STALE_REVISION", "IDEMPOTENCY_CONFLICT"):
        return 409
    if code == "CURSOR_EXPIRED":
        return 410
    if code in ("SERVICE_UNAVAILABLE", "MODEL_UNAVAILABLE", "GATEWAY_UNAVAILABLE"):
        return 503
    return 400


def create_server(state: EduAgentState) -> EduAgentServer:
    """Bind the loopback socket and return a ready-to-serve HTTP server."""
    config = state.config
    if config.host != LOOPBACK_BIND_ADDRESS:
        raise ValueError("the Edu Agent must bind %s only" % LOOPBACK_BIND_ADDRESS)
    server = EduAgentServer((LOOPBACK_BIND_ADDRESS, config.port), state)
    server.timeout = 0.2
    return server
