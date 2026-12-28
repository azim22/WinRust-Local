"""Local release signer; no network and no publication. Private key encrypted with DPAPI-bound password."""
import argparse, ctypes, hashlib, json, os, pathlib, re, secrets, shutil, subprocess, tempfile, tomllib
from ctypes import wintypes
ROOT = pathlib.Path(__file__).resolve().parents[1]
KEYDIR = pathlib.Path(os.environ["LOCALAPPDATA"]) / "WinRust-Local" / "signing"
PEM = KEYDIR / "ed25519.enc.pem"
PASSWORD = KEYDIR / "password.dpapi"
PUBLIC = ROOT / "update-key.pub"
OPENSSL = pathlib.Path(os.environ["ProgramFiles"]) / "Git" / "usr" / "bin" / "openssl.exe"
SPKI = bytes.fromhex("302a300506032b6570032100")
class Blob(ctypes.Structure):
    _fields_ = [("cbData", wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_ubyte))]
def dpapi(data, protect):
    buf = (ctypes.c_ubyte * len(data)).from_buffer_copy(data)
    inp = Blob(len(data), ctypes.cast(buf, ctypes.POINTER(ctypes.c_ubyte)))
    out = Blob()
    f = ctypes.windll.crypt32.CryptProtectData if protect else ctypes.windll.crypt32.CryptUnprotectData
    f.argtypes = [ctypes.POINTER(Blob), ctypes.c_void_p, ctypes.POINTER(Blob), ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(Blob)]
    f.restype = wintypes.BOOL
    if not f(ctypes.byref(inp), None, None, None, None, 1, ctypes.byref(out)):
        raise ctypes.WinError()
    try:
        return ctypes.string_at(out.pbData, out.cbData)
    finally:
        ctypes.windll.kernel32.LocalFree.argtypes = [ctypes.c_void_p]
        ctypes.windll.kernel32.LocalFree(out.pbData)
def openssl(args, password=None):
    proc = subprocess.run([str(OPENSSL), *map(str,args)], input=password, capture_output=True)
    if proc.returncode:
        raise RuntimeError("OpenSSL operation failed: " + proc.stderr.decode(errors="replace"))
    return proc.stdout
def get_password():
    return dpapi(PASSWORD.read_bytes(), False)
def pub_raw(password):
    der = openssl(["pkey","-in",PEM,"-passin","stdin","-pubout","-outform","DER"],password)
    if len(der)!=44 or not der.startswith(SPKI):
        raise ValueError("Invalid Ed25519 public key")
    return der[12:]
def sign_verified(datafile, password, public):
    sig = openssl(["pkeyutl","-sign","-rawin","-inkey",PEM,"-passin","stdin","-in",datafile],password)
    if len(sig)!=64: raise ValueError("Invalid signature length")
    with tempfile.TemporaryDirectory() as d:
        d=pathlib.Path(d); (d/"public.der").write_bytes(SPKI+public); (d/"sig.bin").write_bytes(sig)
        openssl(["pkeyutl","-verify","-rawin","-pubin","-keyform","DER","-inkey",d/"public.der","-in",datafile,"-sigfile",d/"sig.bin"])
    return sig
def init():
    if PEM.exists() or PASSWORD.exists():
        raise FileExistsError("Signing identity exists; refuse to regenerate or replace")
    KEYDIR.mkdir(parents=True,exist_ok=True)
    password=(secrets.token_hex(48)+"\n").encode("ascii")
    encrypted=openssl(["genpkey","-algorithm","ED25519","-aes-256-cbc","-pass","stdin"],password)
    assert b"BEGIN ENCRYPTED PRIVATE KEY" in encrypted
    protected=dpapi(password,True)
    with PASSWORD.open("xb") as f: f.write(protected)
    with PEM.open("xb") as f: f.write(encrypted)
    assert get_password()==password
    public=pub_raw(password)
    with tempfile.TemporaryDirectory() as d:
        data=pathlib.Path(d)/"probe.txt";data.write_bytes(b"WinRust Local signing identity check\n")
        sign_verified(data,password,public)
    PUBLIC.write_text(public.hex()+"\n",encoding="ascii",newline="\n")
    print("Encrypted private key created outside repository; DPAPI and Ed25519 sign/verify passed.")
    print("Public key SHA-256:",hashlib.sha256(public).hexdigest())
def prepare(args):
    if not re.fullmatch(r"v\d+\.\d+\.\d+",args.version):
        raise ValueError("Expected version vX.Y.Z")
    expected="v"+tomllib.loads((ROOT/"Cargo.toml").read_text(encoding="utf-8"))["package"]["version"]
    if args.version!=expected: raise ValueError(f"Version must match Cargo.toml: {expected}")
    current=subprocess.check_output(["git","-C",str(ROOT),"rev-parse","HEAD"],text=True).strip()
    if subprocess.check_output(["git","-C",str(ROOT),"status","--porcelain"],text=True).strip():
        raise ValueError("Working tree must be clean before signing")
    info=json.loads((args.artifact/"build-info.json").read_text(encoding="utf-8-sig"))
    if info["commit"]!=current or info["version"]!=args.version:
        raise ValueError("Artifact commit or version does not match local source")
    exe=args.artifact/"WinRust.exe"
    digest=hashlib.sha256(exe.read_bytes()).hexdigest()
    if digest!=info["sha256"].lower() or digest!=args.approved_sha256.lower():
        raise ValueError("Artifact SHA-256 does not match the independently approved value")
    password=get_password(); public=pub_raw(password)
    if public.hex()!=PUBLIC.read_text(encoding="ascii").strip():
        raise ValueError("Local signing identity does not match compiled public key")
    args.output.mkdir(parents=True,exist_ok=False)
    dst=args.output/"WinRust.exe"; shutil.copyfile(exe,dst)
    if hashlib.sha256(dst.read_bytes()).hexdigest()!=digest: raise ValueError("Copied EXE changed")
    manifest=args.output/"manifest.txt"
    manifest.write_text(f"winrust-manifest 1\nversion {args.version}\n{digest} WinRust.exe\n",encoding="ascii",newline="\n")
    sig=sign_verified(manifest,password,public)
    (args.output/"manifest.sig").write_text(sig.hex()+"\n",encoding="ascii",newline="\n")
    print("Signed and verified. No tag, upload, or release was made.")
parser=argparse.ArgumentParser()
sub=parser.add_subparsers(dest="cmd",required=True)
sub.add_parser("init")
p=sub.add_parser("prepare")
p.add_argument("--version",required=True)
p.add_argument("--artifact",type=pathlib.Path,required=True)
p.add_argument("--approved-sha256",required=True)
p.add_argument("--output",type=pathlib.Path,required=True)
if __name__=="__main__":
    args=parser.parse_args()
    init() if args.cmd=="init" else prepare(args)
