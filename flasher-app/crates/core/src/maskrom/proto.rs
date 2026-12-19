//! Mirror of `writer/proto.h` (the test below keeps them equal).

use crate::stock;

pub const WR_LOAD: u32 = 0xa0c0_0000;
pub const WR_MAX_CODE: u32 = 0x0004_0000;
pub const WR_PLAN: u32 = 0xa0b0_0000;
pub const WR_STATUS: u32 = 0xa0a0_0000;
pub const WR_STATUS_LEN: u32 = 0x0000_4000;
pub const WR_CLEAR_LEN: u32 = 0x0000_8000;
pub const WR_IMAGE: u32 = 0xa100_0000;
pub const WR_MAX_BLOCKS: u32 = 768;

pub const PLAN_MAGIC: u32 = 0x5057_4644;
pub const STATUS_MAGIC: u32 = 0x5357_4644;
pub const PROTO_VERSION: u32 = 3;
pub const PLAN_SIZE: u32 = 512;
pub const MAX_PAIRS: u32 = 4;

pub const CMD_PROBE: u32 = 1;
pub const CMD_WRITE: u32 = 2;
pub const FLAG_SKIP_SAME: u32 = 1;

pub const MTD2_FIRST: u32 = 80;
pub const MTD2_BLOCKS: u32 = 1024;
pub const MAX_BAD: u32 = 64;

pub const S_MAGIC: usize = 0;
pub const S_VERSION: usize = 1;
pub const S_STATE: usize = 2;
pub const S_ERROR: usize = 3;
pub const S_DETAIL: usize = 4;
pub const S_STEPS: usize = 5;
pub const S_ERASED: usize = 6;
pub const S_NAND_ID: usize = 7;
pub const S_A0: usize = 8;
pub const S_B0: usize = 9;
pub const S_CONFIG0: usize = 10;
pub const S_CPCCR: usize = 11;
pub const S_CPAPCR: usize = 12;
pub const S_CPMPCR: usize = 13;
pub const S_DONE: usize = 14;
pub const S_WRITTEN: usize = 15;
pub const S_SKIPPED: usize = 16;
pub const S_RETRIED: usize = 17;
pub const S_ECC_FIXED: usize = 18;
pub const S_NBAD: usize = 19;
pub const S_PHYS: usize = 20;
pub const S_HASHED: usize = 21;
pub const S_TOTAL: usize = 22;
pub const S_CP0_STATUS: usize = 23;
pub const S_IMG_SHA: usize = 24;
pub const S_FINAL_SHA: usize = 32;
pub const S_BASE: usize = 40;
pub const S_CYCLES: usize = 72;
pub const S_ECC_UNCOR: usize = 88;
pub const S_ECC_UNCOR_PG: usize = 89;
pub const S_PAIR: usize = 90;
pub const S_BAD: usize = 96;
pub const S_OOB_P0: usize = 1024;
pub const S_OOB_P1: usize = 2048;
pub const S_OOB_P0_ECC: usize = 3072;

pub const ST_NEW: u32 = 0;
pub const ST_GATE: u32 = 1;
pub const ST_IMAGE: u32 = 2;
pub const ST_SCAN: u32 = 3;
pub const ST_WRITE: u32 = 4;
pub const ST_FINAL: u32 = 5;
pub const ST_DONE: u32 = 6;
pub const ST_FAILED: u32 = 15;

pub const E_OK: u32 = 0;
pub const E_PLAN: u32 = 1;
pub const E_NAND_ID: u32 = 2;
pub const E_SFC: u32 = 3;
pub const E_IMAGE_SHA: u32 = 5;
pub const E_BASE_HEADER: u32 = 6;
pub const E_BASE_MISMATCH: u32 = 7;
pub const E_BASE_ECC: u32 = 8;
pub const E_TOO_MANY_BAD: u32 = 9;
pub const E_OOB_UNSTABLE: u32 = 10;
pub const E_UNLOCK: u32 = 11;
pub const E_BLOCK: u32 = 12;
pub const E_NO_SPACE: u32 = 13;
pub const E_FINAL: u32 = 14;
pub const E_STATE: u32 = 15;

/// Every chip in `writer/chips.h`: the 2 Gbit 2 KiB-page SPI NANDs of FiiO's stock kernel.
pub const NAND_CHIPS: &[(u32, &str)] = &[
    (0xc8d2, "GigaDevice GD5F2GQ4UB"),
    (0xc8b2, "GigaDevice GD5F2GQ4UC"),
    (0xc852, "GigaDevice GD5F2GQ5UE"),
    (0xc832, "GigaDevice GD5F2GQ5UExxH"),
    (0xc892, "GigaDevice GD5F2GM7UE"),
    (0xc222, "Macronix MX35LF2GE4AB"),
    (0xc226, "Macronix MX35LF2GE4AD"),
    (0xc2a6, "Macronix MX35UF2GE4AD"),
    (0xa1e2, "Paragon PN26G02AW"),
    (0xe572, "Dosilicon DS35Q2GA"),
    (0xe5f2, "Dosilicon DS35Q2GB"),
    (0xe522, "Dosilicon DS35Q2GA-1V8"),
    (0xe5b2, "Dosilicon DS35Q2GBS"),
    (0xcd72, "Foresee F35SQA002G"),
    (0x0bf2, "XTX XT26G02B"),
    (0x0b12, "XTX XT26G02C"),
    (0xba72, "Zetta ZD35Q2GA"),
    (0x2c24, "XTX XT26G02E"),
    (0xa1e5, "FMSH FM25S02A"),
    (0xc952, "HeYangTek HYF2GQ4U"),
    (0x9ca1, "XCSP XCSP2AAWH"),
];

pub fn nand_name(id: u32) -> Option<&'static str> {
    NAND_CHIPS.iter().find(|c| c.0 == id).map(|c| c.1)
}

pub fn error_text(e: u32, detail: u32) -> String {
    match e {
        E_PLAN => format!("the writer rejected the flash plan ({detail})"),
        E_NAND_ID => format!(
            "unknown NAND chip (ID {:04x}, {:04x} read without the address byte): not one of the 256 MiB chips FiiO's stock kernel supports",
            detail & 0xffff,
            detail >> 16
        ),
        E_SFC => format!("the NAND controller did not respond ({detail})"),
        E_IMAGE_SHA => "the image arrived corrupted over USB (sha256 differs); try another cable or port".into(),
        E_BASE_HEADER => format!("{} has no valid header", base_name(detail)),
        E_BASE_MISMATCH => format!(
            "{} is not FiiO's; discfw installs only on a Disc with stock firmware {} (update the stock firmware to {} first)",
            base_name(detail),
            stock::names(),
            stock::newest().name
        ),
        E_BASE_ECC => format!("the stock kernel or recovery reads back different from FiiO's, and page {detail} reports an uncorrectable NAND error"),
        E_TOO_MANY_BAD => format!("{detail} bad blocks in the rootfs partition"),
        E_OOB_UNSTABLE => format!("bad-block marker of block {detail} reads inconsistently"),
        E_UNLOCK => "could not unlock the NAND for writing".into(),
        E_BLOCK => format!("NAND block {detail} keeps failing to write"),
        E_NO_SPACE => format!("only {detail} good blocks for the image"),
        E_FINAL if detail == u32::MAX => "the written rootfs reads back different from the image".into(),
        E_FINAL => format!("uncorrectable NAND error reading back page {detail}"),
        E_STATE => format!("writer called in an unexpected state {detail}"),
        _ => format!("writer error {e} ({detail})"),
    }
}

fn base_name(i: u32) -> &'static str {
    match i {
        0 => "the main kernel",
        1 => "the recovery kernel",
        _ => "the recovery rootfs",
    }
}

#[cfg(test)]
mod tests {
    use std::collections::HashMap;

    #[test]
    fn matches_proto_h() {
        let text = include_str!("../../../../writer/proto.h");
        let defs: HashMap<&str, u64> = text
            .lines()
            .filter_map(|l| {
                let mut it = l.split_whitespace();
                (it.next()? == "#define").then_some(())?;
                let name = it.next()?;
                let v = it.next()?.trim_end_matches('u');
                let v = if let Some(h) = v.strip_prefix("0x") { u64::from_str_radix(h, 16).ok()? } else { v.parse().ok()? };
                Some((name, v))
            })
            .collect();
        let rust: &[(&str, u64)] = &[
            ("WR_LOAD", super::WR_LOAD as u64),
            ("WR_MAX_CODE", super::WR_MAX_CODE as u64),
            ("WR_PLAN", super::WR_PLAN as u64),
            ("WR_STATUS", super::WR_STATUS as u64),
            ("WR_STATUS_LEN", super::WR_STATUS_LEN as u64),
            ("WR_CLEAR_LEN", super::WR_CLEAR_LEN as u64),
            ("WR_IMAGE", super::WR_IMAGE as u64),
            ("WR_MAX_BLOCKS", super::WR_MAX_BLOCKS as u64),
            ("PLAN_MAGIC", super::PLAN_MAGIC as u64),
            ("STATUS_MAGIC", super::STATUS_MAGIC as u64),
            ("PROTO_VERSION", super::PROTO_VERSION as u64),
            ("PLAN_SIZE", super::PLAN_SIZE as u64),
            ("MAX_PAIRS", super::MAX_PAIRS as u64),
            ("CMD_PROBE", super::CMD_PROBE as u64),
            ("CMD_WRITE", super::CMD_WRITE as u64),
            ("FLAG_SKIP_SAME", super::FLAG_SKIP_SAME as u64),
            ("MTD2_FIRST", super::MTD2_FIRST as u64),
            ("MTD2_BLOCKS", super::MTD2_BLOCKS as u64),
            ("MAX_BAD", super::MAX_BAD as u64),
        ];
        let mut checked = 0;
        for (name, v) in rust {
            assert_eq!(defs.get(name), Some(v), "{name}");
            checked += 1;
        }
        macro_rules! same {
            ($($n:ident),*) => { $( assert_eq!(defs.get(stringify!($n)), Some(&(super::$n as u64)), stringify!($n)); checked += 1; )* };
        }
        same!(
            S_MAGIC, S_VERSION, S_STATE, S_ERROR, S_DETAIL, S_STEPS, S_ERASED, S_NAND_ID, S_A0, S_B0, S_CONFIG0, S_CPCCR,
            S_CPAPCR, S_CPMPCR, S_DONE, S_WRITTEN, S_SKIPPED, S_RETRIED, S_ECC_FIXED, S_NBAD, S_PHYS, S_HASHED, S_TOTAL, S_CP0_STATUS,
            S_IMG_SHA, S_FINAL_SHA, S_BASE, S_CYCLES, S_ECC_UNCOR, S_ECC_UNCOR_PG, S_PAIR, S_BAD, S_OOB_P0, S_OOB_P1, S_OOB_P0_ECC, ST_NEW, ST_IMAGE, ST_GATE,
            ST_SCAN, ST_WRITE, ST_FINAL, ST_DONE, ST_FAILED, E_OK, E_PLAN, E_NAND_ID, E_SFC, E_IMAGE_SHA,
            E_BASE_HEADER, E_BASE_MISMATCH, E_BASE_ECC, E_TOO_MANY_BAD, E_OOB_UNSTABLE, E_UNLOCK, E_BLOCK, E_NO_SPACE,
            E_FINAL, E_STATE
        );
        let in_header = defs.keys().filter(|k| k.starts_with("S_") || k.starts_with("ST_") || k.starts_with("E_")).count();
        assert!(checked >= in_header, "proto.h has constants the Rust mirror lacks");
    }

    #[test]
    fn names_every_chip_of_chips_h() {
        let text = include_str!("../../../../writer/chips.h");
        let mut ids: Vec<u32> = text.lines().filter_map(|l| u32::from_str_radix(l.trim().strip_prefix("{0x")?.split(',').next()?, 16).ok()).collect();
        let mut named: Vec<u32> = super::NAND_CHIPS.iter().map(|c| c.0).collect();
        assert_eq!(ids.len(), 21);
        ids.sort();
        named.sort();
        assert_eq!(ids, named);
    }
}
