import os
import unittest
from unittest.mock import patch
from sigflow_edu_agent.model_client import ModelClient
from sigflow_edu_agent.local_model_config import valid_model_config, load_model_config
try:
    from sigflow_teaching_core.deepseek import DeepSeekConfig, DeepSeekProvider
except ImportError:
    DeepSeekConfig = DeepSeekProvider = None

@unittest.skipIf(DeepSeekConfig is None, 'requires the optional teaching core')
class SharedSettingsTests(unittest.TestCase):
    def setUp(self):
        from sigflow_teaching_core.credentials import load_config
        self.real_load_config = load_config
        self.config = DeepSeekConfig("offline-fake-key", "offline-model")
        env = patch.dict(os.environ, {}, clear=True)
        env.start(); self.addCleanup(env.stop)
        store = patch("sigflow_teaching_core.credentials.load_config", return_value=self.config)
        self.load = store.start(); self.addCleanup(store.stop)

    def test_both_clients_use_saved_credentials_without_network(self):
        client = ModelClient()
        self.assertTrue(client.status.available)
        self.assertEqual(client.status.model, DeepSeekProvider.from_settings().config.model)
        self.assertEqual(client._api_key, self.config.api_key)
        wire = client.status.to_wire()
        self.assertEqual(wire["source"], "encrypted_file")
        self.assertEqual(wire["connectivity"], "unverified")
        self.assertNotIn(self.config.api_key, str(wire))

    def test_partial_environment_falls_back_without_field_mixing(self):
        os.environ["DEEPSEEK_MODEL"] = "partial-override"
        client = ModelClient()
        self.assertEqual(client.status.model, "offline-model")
        self.assertEqual(DeepSeekProvider.from_settings().config, self.config)
        self.assertIn("incomplete_environment", client.status.reason)

    def test_deepseek_endpoint_without_model_uses_saved_complete_config(self):
        os.environ.update(SIGFLOW_EDU_MODEL_API_KEY='incomplete-fake-key',
                          SIGFLOW_EDU_MODEL_BASE_URL='https://api.deepseek.com/v1')
        client = ModelClient()
        self.assertEqual(client.status.model, self.config.model)
        self.assertEqual(client._api_key, self.config.api_key)
        self.assertIn('incomplete_environment', client.status.reason)

    def test_partial_without_saved_config_has_specific_reason(self):
        self.load.return_value = None
        os.environ["DEEPSEEK_MODEL"] = "partial-override"
        status = ModelClient().status
        self.assertFalse(status.available)
        self.assertIn("incomplete_environment", status.reason)

    def test_explicit_other_provider_never_uses_deepseek_store(self):
        os.environ["SIGFLOW_EDU_MODEL_PROVIDER"] = "openai-compatible"
        self.assertFalse(ModelClient().status.available)
        self.load.assert_not_called()
        from sigflow_teaching_core.domain import ProviderError
        with self.assertRaises(ProviderError):
            DeepSeekProvider.from_settings()

    def test_complete_environment_wins(self):
        os.environ.update(DEEPSEEK_API_KEY="offline-env-key", DEEPSEEK_MODEL="env-model")
        client = ModelClient()
        self.assertEqual(client.status.model, "env-model")
        self.assertEqual(DeepSeekProvider.from_settings().config.model, "env-model")
        self.load.assert_not_called()

    def test_unreadable_store_reports_safe_reason(self):
        from sigflow_teaching_core.credentials import CredentialError
        self.load.side_effect = CredentialError("key_store_invalid")
        status = ModelClient().status
        self.assertFalse(status.available)
        self.assertIn("key_store_invalid", status.reason)

    def test_slashes_and_legacy_metadata(self):
        config = DeepSeekConfig("offline-key", "offline-model", "https://api.deepseek.com/v1/")
        self.assertEqual(config.base_url, "https://api.deepseek.com/v1")
        self.assertTrue(valid_model_config(dict(api_key="offline-key", model="m", base_url="https://api.deepseek.com/", timeout=30)))

    def test_partial_env_can_use_explicit_legacy_file_without_mixing(self):
        os.environ['DEEPSEEK_MODEL'] = 'partial'
        self.assertTrue(load_model_config(dict(api_key='legacy-fake-key', model='legacy-model',
            base_url='https://api.deepseek.com/'), source='local_file'))
        client = ModelClient()
        self.assertEqual(client.status.model, 'legacy-model')
        self.assertEqual(client.status.source, 'local_file')
        self.assertEqual(DeepSeekProvider.from_settings().config.model, 'legacy-model')

    def test_local_disable_does_not_decrypt_saved_credentials(self):
        os.environ['SIGFLOW_EDU_LOCAL_MODEL_DISABLE'] = '1'
        self.assertFalse(ModelClient().status.available)
        self.load.assert_not_called()

    def test_complete_invalid_override_never_silently_uses_saved_key(self):
        os.environ.update(DEEPSEEK_API_KEY='fake-key', DEEPSEEK_MODEL='m',
                          DEEPSEEK_BASE_URL='https://untrusted.invalid')
        self.assertFalse(ModelClient().status.available)
        self.load.assert_not_called()

    def test_teaching_capability_reports_source_and_unverified_connectivity(self):
        from types import SimpleNamespace
        from sigflow_edu_agent.teaching_routes import capabilities
        from sigflow_teaching_core.host.factory import make_factory
        from sigflow_teaching_core.clients.gateway import GatewayConfig
        factory = make_factory(GatewayConfig(12345, 'offline-token', 'inst-1'))
        service = SimpleNamespace(native_reference_enabled=False,
            runtime=SimpleNamespace(factory=factory, teaching_memory_configured=False))
        result = capabilities(service)
        self.assertTrue(result['model_available'])
        self.assertEqual(result['model_source'], 'encrypted_file')
        self.assertEqual(result['model_connectivity'], 'unverified')
        self.assertNotIn(self.config.api_key, str(result))

    @unittest.skipUnless(os.name == 'nt', 'requires current-user Windows DPAPI')
    def test_real_encrypted_file_is_shared_without_network(self):
        import tempfile
        from pathlib import Path
        from sigflow_teaching_core.credentials import save_config
        with tempfile.TemporaryDirectory(prefix='shared-model-config-') as folder:
            path = Path(folder) / 'credentials.json'
            save_config(self.config, path)
            self.assertNotIn(self.config.api_key.encode(), path.read_bytes())
            os.environ['SIGFLOW_DEEPSEEK_CONFIG'] = str(path)
            self.load.side_effect = self.real_load_config
            with patch('http.client.HTTPSConnection', side_effect=AssertionError('unexpected network')):
                client = ModelClient()
                provider = DeepSeekProvider.from_settings()
            self.assertEqual(client._api_key, provider.config.api_key)
            self.assertEqual(client.status.model, provider.config.model)
            self.assertEqual(client.status.source, 'encrypted_file')

if __name__ == "__main__":
    unittest.main()
