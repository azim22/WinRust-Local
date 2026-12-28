"""Read-only static trust-boundary regression check (not a full runtime audit)."""
from pathlib import Path
import hashlib, re
root=Path(__file__).resolve().parents[1]
def read(p): return (root/p).read_text(encoding="utf-8-sig")
u=read("common/src/install/updates.rs")
assert 'RELEASE_BASE: &str = "https://github.com/azim22/WinRust-Local/releases"' in u
assert 'LOCAL_FORK: bool = true' in u
key=read("update-key.pub").strip()
assert re.fullmatch(r"[0-9a-f]{64}",key)
assert hashlib.sha256(bytes.fromhex(key)).hexdigest() != "c46b0619beb7bdac18ff90fcabe5cd69d567cc93f2649de34bfc9b459a08db7d"
assert 'include_str!("../../update-key.pub")' in read("src/update/mod.rs")
m=read("common/src/mods.rs")
for name in ("dir","fetch","fetch_bytes","install"):
    start=m.index("pub fn "+name+"(")
    body=m[m.index("{",start)+1:]
    assert "crate::install::LOCAL_FORK" in body[:220], name
assert "crate::install::LOCAL_FORK" in read("common/src/store/install.rs").split("pub fn install_project(",1)[1][:250]
for path in ("scripts/release.ps1","scripts/publish.ps1","scripts/sign-mods.ps1"):
    text=read(path); assert "Upstream publishing is disabled" in text
assert [x.name for x in (root/".github/workflows").glob("*.yml")]==["local-build.yml"]
assert "permissions:\n  contents: read" in read(".github/workflows/local-build.yml")
assert "persist-credentials: false" in read(".github/workflows/local-build.yml")
print("PASS: own release URL/key, mod gates, upstream publishing blocked, reviewed CI only.")
