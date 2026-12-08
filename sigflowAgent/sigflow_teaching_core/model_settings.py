"""Local DeepSeek settings resolution; no network and no environment mutation."""
from dataclasses import dataclass, field
import os


@dataclass(frozen=True)
class Resolution:
    config: object = field(default=None, repr=False)
    source: str = 'none'
    reason: str = 'model_unconfigured'


def resolve_deepseek():
    from .deepseek import DeepSeekConfig
    from .domain import ProviderError
    from .credentials import load_config, CredentialError

    selected = os.environ.get('SIGFLOW_EDU_MODEL_PROVIDER', '').strip().lower()
    if selected and selected != 'deepseek':
        return Resolution(reason='model_provider_unavailable')
    unified = ('SIGFLOW_EDU_MODEL_API_KEY', 'SIGFLOW_EDU_MODEL_NAME', 'SIGFLOW_EDU_MODEL_BASE_URL')
    legacy = ('DEEPSEEK_API_KEY', 'DEEPSEEK_MODEL', 'DEEPSEEK_BASE_URL')
    # Select a whole group. Never combine a new key with an old saved model.
    keys = unified if selected or any(k in os.environ for k in unified) else legacy
    present = selected or any(k in os.environ for k in keys)
    incomplete = False
    if present:
        key, model = (os.environ.get(k, '').strip() for k in keys[:2])
        if key and model:
            try:
                config = DeepSeekConfig(key, model, os.environ.get(keys[2], 'https://api.deepseek.com'))
            except ProviderError:
                return Resolution(source='environment', reason='invalid_environment')
            source = os.environ.get('SIGFLOW_EDU_MODEL_CONFIG_SOURCE') if keys == unified else None
            if source not in ('bootstrap', 'local_file'):
                source = 'environment'
            return Resolution(config, source, 'configured')
        incomplete = True
    if os.environ.get('SIGFLOW_EDU_LOCAL_MODEL_DISABLE'):
        return Resolution(reason='local_model_disabled')
    try:
        config = load_config()
    except CredentialError as error:
        # CredentialError codes are fixed; do not forward arbitrary exceptions.
        code = str(error)
        if code not in {'key_store_invalid', 'key_store_unavailable', 'key_store_unsupported'}:
            code = 'key_store_unavailable'
        return Resolution(source='encrypted_file', reason=code)
    if config is not None:
        return Resolution(config, 'encrypted_file',
                          'incomplete_environment_saved_fallback' if incomplete else 'configured')
    return Resolution(reason='incomplete_environment' if incomplete else 'model_unconfigured')
