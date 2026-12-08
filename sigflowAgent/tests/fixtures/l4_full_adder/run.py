"""Isolated L4 full-adder acceptance with real Gateway and Verilator jobs."""

import argparse
from contextlib import contextmanager
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import secrets
import shutil
import tempfile
import time

from sigflow_teaching_core.clients.gateway import GatewayConfig
from sigflow_teaching_core.clients.waveform import GatewayWaveformReader
from sigflow_teaching_core.contracts.plan import build_plan_card
from sigflow_teaching_core.host.acceptance_support import require, wait_for
from sigflow_teaching_core.host.closed_loop import Child, HTTP, check_ready, close_children
from sigflow_teaching_core.host.materials import ReviewedMaterialProvider
from sigflow_teaching_core.host.reference import POLICY
from sigflow_teaching_core.host.runtime import parse_plan
from sigflow_teaching_core.host.simulation_acceptance import (
    simulation_environment, verify_report, verify_wave_artifact,
)
from sigflow_teaching_core.runtime.gateway_session import SessionBinding


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
ISSUE_ID = 'full-adder-carry-cin'
PORTS = ('a', 'b', 'cin', 'cout', 'sum')
TERMINAL = {'Succeeded', 'Failed', 'Cancelled', 'TimedOut', 'Rejected'}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def read_samples(reader, binding, artifact_id, *, corrected):
    description = reader.describe(binding, artifact_id)
    require(description.timescale == '1ns' and description.start_tick == 0
            and description.end_tick >= 80, 'full_adder_timeline_missing')
    # Use a single instance with the five top-level I/O ports. Pick the
    # outermost match so internal aliases cannot replace the sampled ports.
    groups = {}
    for signal in description.signals:
        parent, _, name = signal.full_name.rpartition('.')
        if name in PORTS and signal.width == 1:
            groups.setdefault(parent, {})[name] = signal.signal_id
    complete = sorted((parent for parent, signals in groups.items() if set(signals) == set(PORTS)),
                      key=lambda parent: len(parent.split('.')) if parent else 0)
    require(bool(complete), 'full_adder_ports_missing')
    signals = groups[complete[0]]
    window = reader.read(binding, artifact_id, signal_ids=tuple(signals[name] for name in PORTS),
                         start_tick='0', end_tick='80')
    samples = []
    for index in range(8):
        tick = str(10 * index + 5)
        observed = [window.value_at(signals[name], tick) for name in PORTS]
        require(all(value in ('0', '1') for value in observed), 'full_adder_unknown_sample')
        inputs = f'{index:03b}'
        require(''.join(observed[:3]) == inputs, 'full_adder_input_order_mismatch')
        expected = f'{inputs.count("1"):02b}'
        expected_variant = expected if corrected else f'{int(inputs.startswith("11"))}{expected[1]}'
        actual = ''.join(observed[3:])
        require(actual == expected_variant, 'full_adder_output_mismatch')
        samples.append(dict(tick=tick, inputs=inputs, observed=actual, expected=expected))
    return samples


@dataclass(frozen=True)
class FixtureProject:
    project: Path
    child: Child
    gateway: HTTP
    ui: HTTP
    instance_id: str
    project_id: str
    route: str
    deadline: float

    def capture(self, *, corrected):
        context = lambda: self.gateway.request('GET', self.route + '/context')
        source = self.project / 'src/full_adder.v'
        template = HERE / ('fixed/full_adder.v' if corrected else 'project/src/full_adder.v')
        old_revision = context()['revision']
        desired = template.read_bytes()
        if source.read_bytes() != desired:
            source.write_bytes(desired)
            self.child.send({'type': 'refresh-project'})
            current = wait_for(context, lambda item: item['revision'] != old_revision,
                               self.deadline, 'full_adder_refresh_timeout')
        else:
            current = context()
        revision = current['revision']
        snapshot = self.gateway.request('POST', self.route + '/snapshots',
                                        dict(expected_revision=revision, require_saved=True), status=201)['snapshot_id']
        scope = dict(project_id=self.project_id, revision=revision, snapshot_id=snapshot)
        plan = dict(**scope, goal='Sample isolated full-adder fixture', max_jobs=2,
                    steps=[dict(step_id='build', capability='eda.sim.build', provider='verilator',
                                params=dict(top='top', testbench='tb')),
                           dict(step_id='run', capability='eda.sim.run', provider='verilator',
                                dependencies=['build'], params=dict(build_step_id='build', duration_ticks='80'))],
                    expected_observations=['Compare literal input vectors to arithmetic sums'])
        package = build_plan_card(parse_plan(plan), 'plan-1', 0)
        plan_hash = 'full-adder-' + secrets.token_hex(12)
        self.ui.close()
        grant = self.ui.request('POST', self.route + '/grants', dict(plan_hash=plan_hash, revision=revision,
                                snapshot_id=snapshot, max_jobs=2, steps=package.card['steps']), status=201)['grant_id']

        def execute(index, plugin, params):
            step = package.card['steps'][index]
            capability = step['capability']
            body = dict(snapshot_id=snapshot, expected_revision=revision, capability=capability,
                        plugin_id=plugin, grant_id=grant, plan_hash=plan_hash, step_id=step['step_id'], params=params)
            job = self.gateway.request('POST', self.route + '/jobs', body, status=202,
                                       key=plan_hash + '-' + step['step_id'])['job_id']
            job_route = '/api/v1/jobs/' + job
            terminal = wait_for(lambda: self.gateway.request('GET', job_route),
                                lambda value: value['state'] in TERMINAL, self.deadline, 'full_adder_job_timeout')
            require(terminal['state'] == 'Succeeded', 'full_adder_job_failed')
            report = wait_for(lambda: self.gateway.request('GET', job_route + '/report'),
                              lambda value: value.get('completeness') == 'complete' and bool(value.get('artifacts')),
                              self.deadline, 'full_adder_report_timeout')
            verify_report(report, scope, job, capability, plugin)
            return job, report

        build, _ = execute(0, 'eda-sim-verilator', dict(top_module='top', testbench='tb'))
        run, report = execute(1, 'eda-sim-verilator-run', dict(build_job_id=build, duration_ticks='80'))
        waves = [item for item in report['artifacts'] if item.get('schema') == 'eda.wave.vcd.v1']
        require(len(waves) == 1, 'full_adder_wave_missing')
        artifact_id = waves[0]['artifact_id']
        metadata = self.gateway.request('GET', '/api/v1/artifacts/' + artifact_id)
        wave = verify_wave_artifact(report, metadata, scope, run)
        binding = SessionBinding(self.instance_id, 'l4-wave-samples', 'integration', self.project_id,
                                 revision, snapshot, run, 'job-report', ISSUE_ID)
        reader = GatewayWaveformReader(GatewayConfig(self.gateway.port, self.gateway.token, self.instance_id))
        samples = read_samples(reader, binding, artifact_id, corrected=corrected)
        return dict(**scope, corrected=corrected, issue_id=ISSUE_ID, real_core=True, real_verilator=True,
                    build_job_id=build, run_job_id=run, input_fingerprint=report['input_fingerprint'],
                    source_sha256=sha256(desired), waveform=wave | {'exact_samples_verified': True}, samples=samples)


@contextmanager
def open_project(gateway_path, directory, *, timeout=180):
    """Keep the real Gateway and its UI/agent authorities alive for acceptance."""
    directory = Path(directory).resolve(strict=True)
    project = shutil.copytree(HERE / 'project', directory / 'project')
    instance = 'inst-' + secrets.token_hex(12)
    nonce = secrets.token_hex(32)
    agent_token, ui_token = (secrets.token_urlsafe(32) for _ in range(2))
    deadline = time.monotonic() + timeout
    env = simulation_environment(directory)
    tool_temp = directory / 'tool-temp'
    tool_temp.mkdir()
    env.update(TEMP=str(tool_temp), TMP=str(tool_temp), TMPDIR=str(tool_temp))
    child = Child([str(Path(gateway_path).resolve(strict=True))], env, cwd=directory)
    gateway = ui = None
    try:
        child.send(dict(project_path=str(project), instance_id=instance, agent_token=agent_token, ui_token=ui_token,
                        nonce=nonce, simulation=True))
        ready = child.ready(min(deadline, time.monotonic() + 20))
        check_ready(ready, instance, nonce, gateway=True)
        gateway, ui = HTTP(ready['port'], agent_token, deadline), HTTP(ready['port'], ui_token, deadline)
        route = '/api/v1/projects/' + ready['project_id']
        yield FixtureProject(project, child, gateway, ui, instance, ready['project_id'], route, deadline)
    finally:
        if gateway is not None:
            gateway.close()
        if ui is not None:
            ui.close()
        close_children(((child, 10),))


def synthetic_provider(directory, fault_result, *, review_is_active=lambda: True):
    """Load only this synthetic issue and the previously verified fault revision."""
    require(fault_result.get('corrected') is False and fault_result.get('real_core') is True
            and fault_result.get('real_verilator') is True
            and dict(inputs='011', expected='10', observed='00') in [
                {key: row[key] for key in ('inputs', 'expected', 'observed')} for row in fault_result['samples']],
            'full_adder_defect_not_verified')
    directory = Path(directory)
    directory.mkdir()
    body = (HERE / 'synthetic-reference.txt').read_bytes()
    reference_id = 'synthetic-full-adder-carry-cin'
    (directory / (reference_id + '.txt')).write_bytes(body)
    now = int(time.time())
    entry = dict(reference_id=reference_id, project_id=fault_result['project_id'], revision=fault_result['revision'],
                 issue_id=ISSUE_ID, policy=POLICY, sha256=sha256(body), reviewers=['fixture-reviewer-a', 'fixture-reviewer-b'],
                 not_before_epoch=now - 1, expires_at_epoch=now + 3600)
    manifest = directory / 'synthetic-manifest.json'
    raw = json.dumps(dict(schema_version='u2.reviewed-materials.v1', references=[entry]), indent=2).encode('utf-8')
    manifest.write_bytes(raw)
    return ReviewedMaterialProvider(manifest, sha256(raw), directory,
                                    lambda candidate: candidate == entry and review_is_active())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--gateway', required=True, type=Path)
    parser.add_argument('--work-dir', required=True, type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    work = args.work_dir.resolve(strict=True)
    require(work.is_dir() and work.is_relative_to(REPO), 'fixture_work_directory_required')
    with tempfile.TemporaryDirectory(prefix='u2-l4-full-adder-', dir=work) as directory:
        with open_project(args.gateway, directory, timeout=300) as project:
            fault = project.capture(corrected=False)
            fixed = project.capture(corrected=True)
            require(fault['revision'] != fixed['revision'] and fault['snapshot_id'] != fixed['snapshot_id'],
                    'full_adder_revision_not_isolated')
    data = json.dumps(dict(status='passed', scenario='synthetic-full-adder-carry-cin',
                           output_order='cout,sum', fault=fault, fixed=fixed), indent=2)
    if args.output is not None:
        args.output.write_text(data + '\n', encoding='utf-8')
    print(data)


if __name__ == '__main__':
    main()
