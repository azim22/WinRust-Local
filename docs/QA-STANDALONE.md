# Local QA: component testing before shell replacement

The standalone CI artifact contains individual binaries plus exact SHA256 and size for each file.
It is a diagnostic artifact, not a release/update channel. Only the standalone folder window of
Rust Explorer is in scope first: invoke a generated test directory, with `--new-window`. Never
invoke `--desktop`, change folder associations, run `rs --install`, install IFEO hooks or disable
Windows services/protections merely to test. Use fixture-only names and files. Keep source commits
and artifacts pinned. Compare cold/warm folder enumeration and search separately; report CPU/RAM,
correctness, UI latency, scaling and clipping separately. Inspect screenshots where the native
test interface permits; geometry or process responsiveness is not a pixel-level visual pass.
Do not run performance-boost/debloat or startup changes during the test. Recheck stock taskbar,
Explorer, and service/registry state after any temporary trial. A standalone pass does not prove
integrated shell installation/uninstall or signed update rollback.

Desktop-click regression: the desktop can share an executable/AUMID with the file manager.
This narrow guard refuses both cached and inferred desktop membership and keeps existing normal-window
short-circuit behavior. Inspired by upstream commit 6240fdd866e96059e1d25c22d368cd592da803df.
