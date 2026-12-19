//! The flash plan (`writer/plan.h`): what to do, the stock recovery it requires, and which image goes with which
//! stock main kernel.

use sha2::{Digest, Sha256};

use super::proto::*;
use crate::stock::{Part, RECOVERY};

/// The image to write when the main kernel is `kernel`.
pub struct Pair {
    pub kernel: &'static Part,
    pub nblocks: u32,
    pub image_sha: [u8; 32],
}

pub struct Plan {
    pub command: u32,
    pub flags: u32,
    pub blocks_per_step: u32,
    pub mib_per_step: u32,
    pub pairs: Vec<Pair>,
}

pub fn unhex(s: &str) -> [u8; 32] {
    let mut out = [0u8; 32];
    for (i, b) in out.iter_mut().enumerate() {
        *b = u8::from_str_radix(&s[i * 2..i * 2 + 2], 16).unwrap();
    }
    out
}

fn part(b: &mut Vec<u8>, p: &Part) {
    b.extend_from_slice(&p.len.to_le_bytes());
    b.extend_from_slice(&unhex(p.sha256));
}

impl Plan {
    pub fn bytes(&self) -> Vec<u8> {
        assert!(self.pairs.len() <= MAX_PAIRS as usize);
        let mut b = Vec::with_capacity(PLAN_SIZE as usize);
        for w in [PLAN_MAGIC, PROTO_VERSION, PLAN_SIZE, self.command, self.pairs.len() as u32, self.flags, self.blocks_per_step, self.mib_per_step] {
            b.extend_from_slice(&w.to_le_bytes());
        }
        for p in &RECOVERY {
            part(&mut b, p);
        }
        for i in 0..MAX_PAIRS as usize {
            match self.pairs.get(i) {
                Some(p) => {
                    part(&mut b, p.kernel);
                    b.extend_from_slice(&p.nblocks.to_le_bytes());
                    b.extend_from_slice(&p.image_sha);
                }
                None => b.resize(b.len() + 72, 0),
            }
        }
        b.resize(PLAN_SIZE as usize - 32, 0);
        let self_sha = Sha256::digest(&b);
        b.extend_from_slice(&self_sha);
        b
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::stock::VERSIONS;

    #[test]
    fn layout() {
        let pairs = VERSIONS.iter().enumerate().map(|(i, v)| Pair { kernel: &v.kernel, nblocks: 600 + i as u32, image_sha: [7 + i as u8; 32] }).collect();
        let p = Plan { command: CMD_WRITE, flags: FLAG_SKIP_SAME, blocks_per_step: 4, mib_per_step: 2, pairs };
        let b = p.bytes();
        let w = |at: usize| u32::from_le_bytes(b[at..at + 4].try_into().unwrap());
        assert_eq!(b.len(), 512);
        assert_eq!(&b[0..4], b"DFWP");
        assert_eq!(w(4), 3);
        assert_eq!(w(16), 2);
        assert_eq!(w(32), 4_051_008);
        assert_eq!(b[36], 0x95);
        assert_eq!(w(68), 16_527_360);
        assert_eq!(w(104), 4_423_744);
        assert_eq!(b[108], 0x1a);
        assert_eq!(w(140), 600);
        assert_eq!(&b[144..176], &[7u8; 32]);
        assert_eq!(b[180], 0x74);
        assert_eq!(w(212), 601);
        assert_eq!(&b[216..248], &[8u8; 32]);
        assert!(b[248..480].iter().all(|&x| x == 0));
        assert_eq!(&b[480..], Sha256::digest(&b[..480]).as_slice());
    }
}
