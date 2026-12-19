//! Rootfs images the flasher accepts: discfw (checked squashfs) or a FiiO stock rootfs (exact hash).

use std::fs::File;
use std::io::Read;
use std::path::{Path, PathBuf};

use sha2::{Digest, Sha256};

use crate::squashfs::{Kind, Squashfs};
use crate::stock::{self, Version};
use crate::{BLOCK, Error, MTD2_MAX_BLOCKS, Result};

pub const BOOT_PATHS: &[(&str, bool)] = &[
    ("/linuxrc", false),
    ("/sbin/init", false),
    ("/etc/inittab", false),
    ("/etc/discfw-release", false),
    ("/usr/sbin/chroot", false),
    ("/oldroot", true),
    ("/usr/data", true),
];
pub const UPDATE_PATHS: &[&str] = &["/usr/sbin/discflash"];

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Flavor {
    Discfw { version: String },
    Stock(&'static Version),
}

#[derive(Debug, Clone)]
pub struct Image {
    pub path: PathBuf,
    pub flavor: Flavor,
    pub file_len: u64,
    /// Squashfs bytes_used rounded up to 4 KiB: everything the player needs.
    pub len: u64,
    pub sha256: String,
    pub has_discflash: bool,
}

impl Image {
    pub fn blocks(&self) -> u32 {
        self.len.div_ceil(BLOCK as u64) as u32
    }

    /// The image cut to its used length and zero-padded to whole 128 KiB blocks.
    pub fn load_blocks(&self) -> Result<Vec<u8>> {
        let mut data = read_prefix(&self.path, self.len)?;
        data.resize(self.blocks() as usize * BLOCK, 0);
        Ok(data)
    }

    /// The image cut to its used length (what `discflash` gets).
    pub fn load_used(&self) -> Result<Vec<u8>> {
        read_prefix(&self.path, self.len)
    }

    pub fn describe(&self) -> String {
        match &self.flavor {
            Flavor::Discfw { version } => format!("{version} ({} blocks)", self.blocks()),
            Flavor::Stock(v) => format!("FiiO stock {} rootfs ({} blocks)", v.name, self.blocks()),
        }
    }
}

fn read_prefix(path: &Path, len: u64) -> Result<Vec<u8>> {
    let mut v = Vec::with_capacity(len as usize);
    File::open(path)?.take(len).read_to_end(&mut v)?;
    if v.len() as u64 != len {
        return Err(Error::Image(format!("{} is shorter than {len} bytes", path.display())));
    }
    Ok(v)
}

fn sha256_prefix(path: &Path, len: u64) -> Result<(String, bool)> {
    let mut f = File::open(path)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 20];
    let mut left = len;
    while left > 0 {
        let want = left.min(buf.len() as u64) as usize;
        let n = f.read(&mut buf[..want])?;
        if n == 0 {
            return Err(Error::Image(format!("{} is shorter than {len} bytes", path.display())));
        }
        h.update(&buf[..n]);
        left -= n as u64;
    }
    let mut tail_zero = true;
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        if buf[..n].iter().any(|&b| b != 0) {
            tail_zero = false;
            break;
        }
    }
    Ok((hex(&h.finalize()), tail_zero))
}

pub fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

/// Validates an image file: a FiiO stock rootfs (by hash) or a discfw image that can boot.
pub fn open(path: &Path) -> Result<Image> {
    let mut head = [0u8; 96];
    let file_len = {
        let mut f = File::open(path).map_err(|e| Error::Image(format!("{}: {e}", path.display())))?;
        f.read_exact(&mut head).map_err(|_| Error::Image(format!("{} is not a squashfs image", path.display())))?;
        f.metadata()?.len()
    };
    let sb = crate::squashfs::Superblock::parse(&head).map_err(|e| Error::Image(format!("{}: {e}", path.display())))?;
    let len = sb.bytes_used.div_ceil(4096) * 4096;
    if len > file_len {
        return Err(Error::Image(format!("{} is truncated: squashfs needs {len} bytes, file has {file_len}", path.display())));
    }
    if len > MTD2_MAX_BLOCKS as u64 * BLOCK as u64 {
        return Err(Error::Image(format!("{} uses {len} bytes; the rootfs partition takes at most 96 MiB", path.display())));
    }
    if stock::VERSIONS.iter().any(|v| v.rootfs_len == len) {
        let (sha, tail_zero) = sha256_prefix(path, len)?;
        if let Some(v) = stock::VERSIONS.iter().find(|v| v.rootfs_len == len && v.rootfs_sha256 == sha) {
            if !tail_zero {
                return Err(Error::Image(format!("{} has data after FiiO's {} rootfs", path.display(), v.name)));
            }
            return Ok(Image { path: path.into(), flavor: Flavor::Stock(v), file_len, len, sha256: sha, has_discflash: false });
        }
    }
    let fs = Squashfs::open(path).map_err(|e| Error::Image(format!("{}: {e}", path.display())))?;
    for &(p, dir) in BOOT_PATHS {
        let kind = fs.kind(p).map_err(|e| Error::Image(format!("{}: {p}: {e}", path.display())))?;
        let ok = match kind {
            Some(Kind::Dir) => dir,
            Some(Kind::File) => !dir,
            _ => false,
        };
        if !ok {
            return Err(Error::Image(format!("{} lacks {p}; refusing an image that cannot boot", path.display())));
        }
    }
    let release = fs
        .read_file("/etc/discfw-release", 4096)
        .map_err(|e| Error::Image(format!("{}: /etc/discfw-release: {e}", path.display())))?
        .unwrap_or_default();
    let line = String::from_utf8_lossy(&release).lines().next().unwrap_or("").trim().to_string();
    if !line.starts_with("discfw ") {
        return Err(Error::Image(format!("{} is not a discfw image (/etc/discfw-release: {line:?})", path.display())));
    }
    let has_discflash = UPDATE_PATHS.iter().all(|p| matches!(fs.kind(p), Ok(Some(Kind::File))));
    let (sha, _) = sha256_prefix(path, len)?;
    Ok(Image { path: path.into(), flavor: Flavor::Discfw { version: line }, file_len, len, sha256: sha, has_discflash })
}
