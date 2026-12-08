# Unified model configuration

Approved scope: share encrypted DeepSeek configuration between base explanations and U2 teaching; diagnose incomplete overrides and keep configuration, connectivity and actual model use distinct. No new settings GUI, proxy support or billable validation.

1. Add offline regressions for encrypted configuration shared by both clients, incomplete environment fallback, provider isolation and safe diagnostics.
2. Introduce a lazy teaching-core settings resolver. Complete explicit credentials win; partial groups fall back to saved credentials with an explicit warning, without mixing fields. Explicit non-DeepSeek provider selections never fall back to DeepSeek.
3. Normalize canonical DeepSeek trailing slashes, retain the endpoint allowlist and encrypted storage format. Accept metadata in the legacy explicitly selected configuration.
4. Expose source and local configuration state, with connectivity marked unverified. Keep model_used as request evidence. Update CLI status and startup diagnostics without printing secrets.
5. Run base-client, configuration, bootstrap and teaching credential regressions. Preserve unrelated uncommitted work.


## Verification and limits

- Offline shared-settings regressions cover DPAPI reuse, source reporting, partial fallback, provider isolation, invalid complete overrides, disabled local storage and teaching capabilities.
- Credential tests use a temporary encrypted file and fake credentials; real user configuration is never modified.
- Existing output-sanitization tests fail 20 subcases on both HEAD and the changed tree. No output-sanitization implementation was changed.
- The sidecar process test `test_stdout_stays_silent_after_ready` receives 503 instead of 201 on HEAD as well; the case depends on Gateway context. The other process tests were exercised, including startup/redaction.
- No real model request, billable connectivity test or new GUI configuration page is included. Restart the host to reload configuration.


## Completion evidence

All five implementation steps are complete. The final focused base/bootstrap/teaching HTTP/shared-settings suite passed 76 tests; credential CLI/storage passed 17, DeepSeek adapter passed 9, and host HTTP passed 16 (118 passing checks in these suites). The shared-settings suite contains 13 new tests, including a temporary real Windows DPAPI file read by both clients without network access. Existing OpenAI-compatible defaults were retained, while an explicitly DeepSeek endpoint with incomplete model settings now falls back to the saved complete configuration.

The two separately investigated baseline failures remain documented above; this is not a claim that every repository test passes. Python-side configuration changes require a host restart, not a C++ rebuild. No real user credential was changed and no model API request was sent.
