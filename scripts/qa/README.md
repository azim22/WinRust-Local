# Taskbar reproducible load fixture

This helper repeats the same own-application window workload on the stock taskbar and the temporary WinRust preview. It does not install any module or replace Explorer. The test requires AC power, a dedicated Windows test desktop, and normal administrator consent for the preview. It leaves all outputs untouched and refuses to reuse an output directory.

Compile-only validation (no application launch):

```powershell
.\scripts\qa\Measure-Taskbar.ps1 -ValidateOnly -OutputDirectory C:\qa\compile-only-01
```

Actual test on an approved test computer with the exact reviewed CI binary:

```powershell
.\scripts\qa\Measure-Taskbar.ps1 -InstallerPath C:\qa\WinRust.exe -ApprovedSha256 '<verified SHA256>' -OutputDirectory C:\qa\run-01
```

Two comparable 45-second phases: eight initial own test windows, 20 periodic actions (five maximizations, five restores, five minimizes and five replacements), 13 opens/closes in total, up to four bounded CPU workers for 30 seconds, abort workload if AC is lost. CSV samples identify the native taskbar by Explorer's process ID, not a similarly named WinRust tray shim. The fixture observes DWM extended frame bounds of its own maximized windows. The runner waits for the normal preview exit, checks stock work area, taskbar geometry, autohide and process state, and fails on an inconsistent result.

Treat p95 timer interval as a proxy for fixture event-loop scheduling, not actual click latency. Working set is not proof of full shell RAM savings; native Explorer is retained in preview. Repeat on comparable devices and conditions, vary/order runs, compare medians and percentiles; never claim a small difference from one pair as improvement. A geometry check is not a pixel-level screenshot or menu test. All outputs stay local and consist of synthetic test metadata only.

Geometry acceptance is limited to one display and a persistent (non-autohiding, non-overlay) taskbar. The verifier checks stable work area, the correct visible bar, and at least five maximized DWM observations with a 1px rounding tolerance. It does not assert visual quality. Replay old fixture data with `Test-TaskbarGeometry.ps1 -SamplesCsv ... -FixtureLog ... -Phase stock|winrust`; `-SelfTest` tests the verifier without launching any application.
