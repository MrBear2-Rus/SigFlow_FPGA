"""Read-only U2 integration example; engineering evidence is an explicit fixture."""
import argparse
import json
from pathlib import Path

from sigflow_teaching_core.courses import SQLiteCourseProvider
from sigflow_teaching_core.domain import Evidence, RunRequest
from sigflow_teaching_core.loop import TeachingLoop


class FixtureSource:
    def collect(self, project_id, revision):
        return Evidence('example-fixture',project_id,revision,'offline','unknown',True,
                        'Offline integration fixture; no engineering conclusion.',origin='fixture')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--course-db', '--db', help='课程数据库路径（--db 已弃用）', type=Path,default=Path('data/course.sqlite'))
    parser.add_argument('--question',default='Verilator UNDRIVEN 是什么意思？')
    args=parser.parse_args()
    state=TeachingLoop(RunRequest('example','frozen','example',args.question),FixtureSource(),
                       course_provider=SQLiteCourseProvider(args.course_db)).run_until_pause()
    print(json.dumps({'stage':state.stage,'status':state.status,'course_status':state.course_status,
                      'course_diagnostics':state.course_diagnostics,
                      'note':'debug.packed_evidence lists the admitted chunk allowlist. Rule fallback makes no course citations.'},
                     ensure_ascii=False,indent=2))


if __name__=='__main__':main()
