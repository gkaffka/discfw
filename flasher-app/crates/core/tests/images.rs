//! Checks against the real build outputs (skipped when they are absent).

use std::path::PathBuf;

use discfw_flasher_core::image::{self, Flavor};
use discfw_flasher_core::squashfs::{Kind, Squashfs};
use discfw_flasher_core::{Reporter, cache, stock};

fn os_dir() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../..")
}

fn existing(rel: &str) -> Option<PathBuf> {
    let p = os_dir().join(rel);
    if p.is_file() {
        Some(p)
    } else {
        eprintln!("skipped: no {}", p.display());
        None
    }
}

#[test]
fn discfw_image_checks() {
    let Some(p) = existing("output/images/rootfs.squashfs") else { return };
    let img = image::open(&p).unwrap();
    let Flavor::Discfw { version } = &img.flavor else { panic!("not discfw") };
    assert!(version.starts_with("discfw 20"), "{version}");
    assert!(img.has_discflash);
    assert_eq!(img.len % 4096, 0);
    assert!(img.len <= img.file_len);
    let fs = Squashfs::open(&p).unwrap();
    assert_eq!(fs.kind("/usr/data").unwrap(), Some(Kind::Dir));
    assert_eq!(fs.kind("/sbin/init").unwrap(), Some(Kind::File));
    assert_eq!(fs.kind("/nonexistent").unwrap(), None);
    let inittab = fs.read_file("/etc/inittab", 1 << 20).unwrap().unwrap();
    assert!(String::from_utf8_lossy(&inittab).contains("respawn"));
    let busybox = fs.read_file("/bin/busybox", 8 << 20).unwrap().unwrap();
    assert_eq!(&busybox[..4], b"\x7fELF");
}

#[test]
fn rejects_non_images() {
    let dir = std::env::temp_dir().join(format!("discfw-flasher-img-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let junk = dir.join("junk.bin");
    std::fs::write(&junk, vec![0x55u8; 4096]).unwrap();
    assert!(image::open(&junk).is_err());
    if let Some(p) = existing("output/images/rootfs.squashfs") {
        let mut d = std::fs::read(&p).unwrap();
        d.truncate(1 << 20);
        let cut = dir.join("cut.sqfs");
        std::fs::write(&cut, &d).unwrap();
        assert!(image::open(&cut).unwrap_err().to_string().contains("truncated"));
    }
    std::fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn stock_decrypts_from_fiio_zip() {
    if std::env::var_os("DISCFW_SLOW_TESTS").is_none() {
        eprintln!("skipped: set DISCFW_SLOW_TESTS=1 (decrypts 80 MB per version)");
        return;
    }
    for v in &stock::VERSIONS {
        let cached = cache::dir().join(v.zip_name);
        let Some(zip) = existing(&format!("dl/stock/{}", v.zip_name)).or_else(|| cached.is_file().then_some(cached)) else { continue };
        let dir = std::env::temp_dir().join(format!("discfw-flasher-stock-{}-{}", v.tag, std::process::id()));
        let (out, got) = stock::build_from_zip(&zip, &dir, &Reporter::new(|_| {})).unwrap();
        assert_eq!(got, v);
        let img = image::open(&out).unwrap();
        assert_eq!(img.flavor, Flavor::Stock(v));
        assert_eq!(img.blocks(), v.rootfs_blocks());
        assert_eq!(discfw_flasher_core::sha256_hex(&img.load_blocks().unwrap()), v.rootfs_blocks_sha256, "{}", v.name);
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
