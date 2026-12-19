//! FiiO's stock firmware versions discfw installs on, and their rootfs rebuilt from FiiO's own update package (never
//! shipped with discfw).

use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};

use aes::Aes256;
use cbc::cipher::{BlockModeDecrypt, KeyIvInit, block_padding::Pkcs7};
use sha2::{Digest, Sha256};

use crate::image::hex;
use crate::{Error, Reporter, Result, cache};

#[derive(Debug, PartialEq, Eq)]
pub struct Part {
    pub len: u32,
    pub sha256: &'static str,
}

/// Recovery 18: kernel (mtd3) and rootfs (mtd4), the same in every version below.
pub const RECOVERY: [Part; 2] = [
    Part { len: 4_051_008, sha256: "9561ccb7ad1bd752eb421509847760a5a88d4ccb49c8a75eb6710b1e9aaf9113" },
    Part { len: 16_527_360, sha256: "73b0f8e834d36c0fae9b23f8832df59195bd0f4252a42a1afe4dd15ce0898780" },
];

#[derive(Debug, PartialEq, Eq)]
pub struct Version {
    pub name: &'static str,
    pub tag: &'static str,
    /// Main kernel (mtd1).
    pub kernel: Part,
    pub rootfs_len: u64,
    pub rootfs_sha256: &'static str,
    /// The rootfs zero-padded to whole 128 KiB blocks, as the writer hashes it.
    pub rootfs_blocks_sha256: &'static str,
    pub zip_name: &'static str,
    pub zip_sha256: &'static str,
}

pub const VERSIONS: [Version; 2] = [
    Version {
        name: "V2.57",
        tag: "v257",
        kernel: Part { len: 4_423_744, sha256: "1a9484efcb64c391b23910306e867cb628af07e059d0d1ccc13e85269e030ed2" },
        rootfs_len: 80_596_992,
        rootfs_sha256: "111e4dd7ee3d7ff91ba7e61181690be7ffd22bd1bbd13ad513f5f015ffb302ae",
        rootfs_blocks_sha256: "015237f8297d8ea15082b35bf599892a9156a5eb9cdcc466a06b4711920dec53",
        zip_name: "SNOWSKY_DISC_update_20260909_v257.zip",
        zip_sha256: "2bfad000609440bcbf492468e9e5f8f3d5e0bade797323431a15b5755688bfcf",
    },
    Version {
        name: "V2.73",
        tag: "v273",
        kernel: Part { len: 4_423_744, sha256: "74c021b70d2f13c15fb0b66f98fef0e26de49b179466fb448b0a21387a6c8153" },
        rootfs_len: 81_620_992,
        rootfs_sha256: "a6d97396d265c9df9ae7fcedc23df34fd1b1f7da30f2e0100f887380007f0073",
        rootfs_blocks_sha256: "9794954ed19a1515083712575d93914bbbc9ead8961debd3ae6614ae6aba0f95",
        zip_name: "SNOWSKY_DISC_update_20261216_v273.zip",
        zip_sha256: "ea48a14a4867495ed0867ce7c123819b64db42a98fbe29f5a36c097cf5cd8b63",
    },
];

const PASSWORD: &[u8] = b"fo123";

impl Version {
    pub fn zip_url(&self) -> String {
        format!("https://fiio-firmware.fiio.net/DISC/{}", self.zip_name)
    }

    pub fn rootfs_blocks(&self) -> u32 {
        self.rootfs_len.div_ceil(crate::BLOCK as u64) as u32
    }

    fn image_name(&self) -> String {
        format!("stock-rootfs-{}.squashfs", self.tag)
    }
}

pub fn by_kernel(len: u32, sha256: &str) -> Option<&'static Version> {
    VERSIONS.iter().find(|v| v.kernel.len == len && v.kernel.sha256 == sha256)
}

/// "V2.57 or V2.73"
pub fn names() -> String {
    let n: Vec<&str> = VERSIONS.iter().map(|v| v.name).collect();
    match n.split_last() {
        Some((last, [])) => last.to_string(),
        Some((last, rest)) => format!("{} or {last}", rest.join(", ")),
        None => String::new(),
    }
}

pub fn newest() -> &'static Version {
    &VERSIONS[VERSIONS.len() - 1]
}

/// `openssl enc -d -aes-256-cbc -pbkdf2 -k fo123`
pub fn decrypt(enc: &[u8]) -> Result<Vec<u8>> {
    if enc.len() < 32 || &enc[..8] != b"Salted__" || !(enc.len() - 16).is_multiple_of(16) {
        return Err(Error::Image("FiiO update part is not an OpenSSL salted file".into()));
    }
    let mut kiv = [0u8; 48];
    pbkdf2::pbkdf2_hmac::<Sha256>(PASSWORD, &enc[8..16], 10_000, &mut kiv);
    let mut buf = enc[16..].to_vec();
    let n = cbc::Decryptor::<Aes256>::new_from_slices(&kiv[..32], &kiv[32..])
        .map_err(|_| Error::Image("bad key".into()))?
        .decrypt_padded::<Pkcs7>(&mut buf)
        .map_err(|_| Error::Image("FiiO update part does not decrypt".into()))?
        .len();
    buf.truncate(n);
    Ok(buf)
}

/// `main_os/ota_v273/rootfs.squashfs.0039.<sha>.enc` → ("v273", 39)
fn part_index(name: &str) -> Option<(&str, u32)> {
    let rest = name.strip_prefix("main_os/ota_")?;
    let slash = rest.find('/')?;
    let file = &rest[slash + 1..];
    let n = file.strip_prefix("rootfs.squashfs.")?;
    if !file.ends_with(".enc") {
        return None;
    }
    Some((&rest[..slash], n.split('.').next()?.parse().ok()?))
}

/// Decrypts the rootfs parts of FiiO's update zip into `dir`; returns the verified image and its version.
pub fn build_from_zip(zip_path: &Path, dir: &Path, rep: &Reporter) -> Result<(PathBuf, &'static Version)> {
    let not_known = || Error::Image(format!("{} is not FiiO's {} update", zip_path.display(), names()));
    let f = File::open(zip_path).map_err(|e| Error::Image(format!("{}: {e}", zip_path.display())))?;
    let mut z = zip::ZipArchive::new(f).map_err(|e| Error::Image(format!("{}: {e}", zip_path.display())))?;
    let mut tag = None;
    let mut parts: Vec<(u32, usize)> = Vec::new();
    for i in 0..z.len() {
        let Some(Ok(name)) = z.name_for_index(i) else { continue };
        let Some((t, n)) = part_index(&name) else { continue };
        if tag.get_or_insert_with(|| t.to_string()) != t {
            return Err(not_known());
        }
        parts.push((n, i));
    }
    let v = VERSIONS.iter().find(|v| tag.as_deref() == Some(v.tag)).ok_or_else(not_known)?;
    parts.sort();
    if parts.is_empty() || parts.iter().enumerate().any(|(k, &(n, _))| n as usize != k) {
        return Err(not_known());
    }
    rep.stage(format!("Decrypting FiiO's {} rootfs", v.name));
    let mut h = Sha256::new();
    let mut out = Vec::with_capacity(v.rootfs_len as usize);
    for (k, &(_, i)) in parts.iter().enumerate() {
        rep.check()?;
        let mut enc = Vec::new();
        z.by_index(i).map_err(|e| Error::Image(e.to_string()))?.read_to_end(&mut enc)?;
        let plain = decrypt(&enc)?;
        h.update(&plain);
        out.extend_from_slice(&plain);
        rep.progress(k as u64 + 1, parts.len() as u64);
    }
    let sha = hex(&h.finalize());
    if out.len() as u64 != v.rootfs_len || sha != v.rootfs_sha256 {
        return Err(Error::Image(format!("decrypted rootfs is {} bytes, sha256 {sha}; expected FiiO's {}", out.len(), v.name)));
    }
    fs::create_dir_all(dir)?;
    let dest = dir.join(v.image_name());
    let tmp = dir.join(format!("{}.part", v.image_name()));
    File::create(&tmp)?.write_all(&out)?;
    fs::rename(&tmp, &dest)?;
    Ok((dest, v))
}

/// The version's stock image from the cache, else downloaded from FiiO and rebuilt.
pub fn image(v: &'static Version, rep: &Reporter) -> Result<PathBuf> {
    let cached = cache::dir().join(v.image_name());
    if cached.is_file() && cache::file_sha256(&cached)? == v.rootfs_sha256 {
        rep.log(format!("using cached {}", cached.display()));
        return Ok(cached);
    }
    let zip_path = cache::fetch(&cache::dir(), &v.zip_url(), v.zip_name, v.zip_sha256, rep)?;
    let (path, got) = build_from_zip(&zip_path, &cache::dir(), rep)?;
    if got != v {
        return Err(Error::Image(format!("{} holds FiiO's {}, not {}", zip_path.display(), got.name, v.name)));
    }
    Ok(path)
}

/// The stock image rebuilt from a FiiO update zip the user gave.
pub fn image_from_zip(zip: &Path, rep: &Reporter) -> Result<PathBuf> {
    Ok(build_from_zip(zip, &cache::dir(), rep)?.0)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_part_names() {
        assert_eq!(part_index("main_os/ota_v257/rootfs.squashfs.0039.d5227910.enc"), Some(("v257", 39)));
        assert_eq!(part_index("main_os/ota_v273/rootfs.squashfs.0000.a6d97396.enc"), Some(("v273", 0)));
        assert_eq!(part_index("recovery/ota_v18/rootfs.squashfs.0000.73b0.enc"), None);
        assert_eq!(part_index("main_os/ota_v257/xImage.0001.abcd.enc"), None);
    }

    #[test]
    fn versions() {
        assert_eq!(names(), "V2.57 or V2.73");
        assert_eq!(newest().name, "V2.73");
        assert_eq!(VERSIONS[0].rootfs_blocks(), 615);
        assert_eq!(VERSIONS[1].rootfs_blocks(), 623);
        assert_eq!(by_kernel(4_423_744, VERSIONS[1].kernel.sha256), Some(&VERSIONS[1]));
        assert_eq!(by_kernel(4_423_745, VERSIONS[1].kernel.sha256), None);
        for v in &VERSIONS {
            assert!(v.zip_name.contains(v.tag) && v.zip_url().ends_with(v.zip_name));
        }
    }
}
