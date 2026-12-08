"""Optional, explicitly selected local development model configuration."""
import json
import os
import logging
from pathlib import Path

LOGGER = logging.getLogger(__name__)


def _explicit_override():
    provider = os.environ.get('SIGFLOW_EDU_MODEL_PROVIDER', '').strip().lower()
    if provider and provider != 'deepseek':
        return True
    # A key without a provider retains the standalone OpenAI-compatible defaults.
    if not provider and os.environ.get('SIGFLOW_EDU_MODEL_API_KEY'):
        return True
    return any(all(os.environ.get(k, '').strip() for k in group) for group in (
        ('SIGFLOW_EDU_MODEL_API_KEY', 'SIGFLOW_EDU_MODEL_NAME'),
        ('DEEPSEEK_API_KEY', 'DEEPSEEK_MODEL')))


def valid_model_config(data):
    if type(data) is not dict or not {'api_key', 'model', 'base_url'} <= set(data):
        return False
    key, model, url = data['api_key'], data['model'], data['base_url']
    return (type(key) is str and 1 <= len(key) <= 512 and
            all(33 <= ord(c) <= 126 for c in key) and
            type(model) is str and 1 <= len(model) <= 128 and
            all(33 <= ord(c) <= 126 for c in model) and
            type(url) is str and url.rstrip('/') in ('https://api.deepseek.com', 'https://api.deepseek.com/v1'))


def load_model_config(data, *, source='bootstrap'):
    if not valid_model_config(data):
        LOGGER.warning('local model configuration rejected: invalid_model_config')
        return False
    if (os.environ.get('SIGFLOW_EDU_LOCAL_MODEL_DISABLE') or
            _explicit_override()):
        return False
    os.environ.update(SIGFLOW_EDU_MODEL_PROVIDER='deepseek', SIGFLOW_EDU_MODEL_API_KEY=data['api_key'],
                      SIGFLOW_EDU_MODEL_NAME=data['model'], SIGFLOW_EDU_MODEL_BASE_URL=data['base_url'].rstrip('/'),
                      SIGFLOW_EDU_MODEL_CONFIG_SOURCE=source)
    return True


def load_local_model_config():
    """Load a launcher-selected local file only if no model was explicitly set.

    The optional file is data, not executable code. Never print its contents or
    overwrite an explicitly selected model/provider. Missing or invalid files
    leave the original rule-mode behavior intact.
    """
    path = os.environ.get('SIGFLOW_EDU_LOCAL_MODEL_CONFIG', '')
    if not path:
        return False
    try:
        with Path(path).open('rb') as stream:
            raw = stream.read(16385)
        if len(raw) > 16384:
            LOGGER.warning('local model configuration rejected: config_too_large')
            return False
        data = json.loads(raw)
    except (OSError, ValueError, TypeError):
        LOGGER.warning('local model configuration rejected: config_unreadable_or_invalid_json')
        return False
    return load_model_config(data, source='local_file')
