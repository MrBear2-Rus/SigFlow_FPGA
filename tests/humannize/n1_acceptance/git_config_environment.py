"""Preserve indexed Git configuration across CTest's loss of empty environment values.

Never discard host-provided overrides. Only use an alternative Git-supported
transport after comparing the complete ordered configuration bytes in memory.
Configuration values are not logged or written to disk.
"""
import os
import subprocess


def preserve_git_config(repo, environment=None):
    env = dict(os.environ if environment is None else environment)
    count = int(env.get('GIT_CONFIG_COUNT', '0'))
    if count < 0:
        raise ValueError('negative GIT_CONFIG_COUNT')
    pairs = []
    empty = False
    for i in range(count):
        key, value = 'GIT_CONFIG_KEY_'+str(i), 'GIT_CONFIG_VALUE_'+str(i)
        if key not in env or value not in env:
            raise ValueError('incomplete indexed Git configuration')
        empty = empty or env[value] == ''
        # Git dequotes this environment value itself; it is never shell code.
        pair = env[key]+'='+env[value]
        pairs.append("'"+pair.replace("'", "'\\''")+"'")
    if not empty:
        return env
    def config(candidate):
        return subprocess.run(['git', '-C', str(repo), 'config', '--null', '--list'],
                              env=candidate, capture_output=True, check=True).stdout
    original = config(env)
    indexed = ' '.join(pairs)
    parameters = env.get('GIT_CONFIG_PARAMETERS', '')
    for ordering in ((indexed, parameters), (parameters, indexed)):
        candidate = env.copy()
        candidate['GIT_CONFIG_COUNT'] = '0'
        candidate['GIT_CONFIG_PARAMETERS'] = ' '.join(x for x in ordering if x)
        if config(candidate) == original:
            return candidate
    raise RuntimeError('cannot preserve ordered Git configuration through CTest')


if __name__ == '__main__':
    import shutil
    import sys
    from pathlib import Path
    command = [shutil.which('ctest') or 'ctest', *sys.argv[1:]]
    raise SystemExit(subprocess.call(command, env=preserve_git_config(Path.cwd())))
