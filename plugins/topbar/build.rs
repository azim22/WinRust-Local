fn main() {
    println!("cargo:rerun-if-changed=app.rc");
    println!("cargo:rerun-if-changed=app.ico");
    embed_resource::compile("app.rc", embed_resource::NONE).manifest_optional().unwrap();
    // wlanapi.dll only on first use: Windows Server without the Wireless LAN Service has none, and a missing import
    // stopped the exe before main (#390). Every Wlan* call asks winrust_common::wlan_api() first.
    // /DELAYLOAD is an MSVC linker flag: the GNU toolchain has no delayimp, so there the DLLs are ordinary imports.
    if std::env::var("CARGO_CFG_TARGET_ENV").as_deref() == Ok("msvc") {
        println!("cargo:rustc-link-arg=/DELAYLOAD:wlanapi.dll");
        println!("cargo:rerun-if-changed=src/liquid/optics_native.cpp");
        cc::Build::new().cpp(true).file("src/liquid/optics_native.cpp").flag("/std:c++20").flag("/EHsc").compile("winrust_optics");
        for lib in ["windowsapp", "d3d11", "dxgi", "d3dcompiler"] {
            println!("cargo:rustc-link-lib={lib}");
        }
        // The graphics backend, file chooser and device panels are optional paths.
        // Keep their DLL initialization out of the default GDI Start menu launch.
        for dll in ["d2d1", "dwrite", "dxgi", "setupapi", "comdlg32", "iphlpapi", "version", "secur32", "bluetoothapis"] {
            println!("cargo:rustc-link-arg=/DELAYLOAD:{dll}.dll");
        }
        println!("cargo:rustc-link-arg=delayimp.lib");
    }
}
