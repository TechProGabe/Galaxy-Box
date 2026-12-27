//! The player's key, and the encrypted and hashed sectors of a Wii partition.
//!
//! A sector is 0x8000 bytes: 0x400 of hashes, then 0x7C00 of data. The hashes form a tree. H0 covers each 0x400 bytes of
//! data, H1 the H0 tables of 8 sectors, H2 the H1 tables of 8 of those, and H3 the H2 tables of all 64, which make a group.
//! The H3 table is outside the encrypted area, and the disc's title metadata holds its hash.

use aes::cipher::{generic_array::GenericArray, BlockDecrypt, KeyInit};
use aes::Aes128;

use super::source::is_zero;
use super::DiscError;
use crate::pack::sha1::{sha1, Digest, Sha1, DIGEST_SIZE};

pub(super) const SECTOR: usize = 0x8000;
pub(super) const HASHES: usize = 0x400;
pub(super) const SECTOR_DATA: usize = SECTOR - HASHES;
pub(super) const GROUP_SECTORS: usize = 64;
pub(super) const GROUP_DATA: usize = SECTOR_DATA * GROUP_SECTORS;
pub(super) const H3_SIZE: usize = 0x18000;

const BLOCKS: usize = SECTOR_DATA / HASHES;
const H1_AT: usize = 0x280;
const H2_AT: usize = 0x340;
/// One H1 or H2 table: 8 hashes.
const TABLE: usize = 8 * DIGEST_SIZE;
const IV_AT: usize = 0x3D0;

/// A 16-byte key, from the player's own file. It stays in memory, and nothing prints it.
#[derive(Clone)]
pub struct Key([u8; 16]);

impl std::fmt::Debug for Key {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        f.write_str("Key(not shown)")
    }
}

impl Key {
    /// Reads what the player gave: 16 bytes; 32 hex digits as text, however they are grouped; or the `keys.bin` that BootMii puts beside a
    /// backup of the player's own console.
    pub fn from_file(contents: &[u8]) -> Result<Self, DiscError> {
        // 256 bytes about the console, then a copy of its one-time memory: 20 bytes of a hash, and the key.
        const BACKUP_SIZE: usize = 0x400;
        const BACKUP_KEY: usize = 0x100 + 20;
        if contents.len() == BACKUP_SIZE {
            return Self::from_file(&contents[BACKUP_KEY..][..16]);
        }
        if let Ok(raw) = contents.try_into() {
            return Ok(Key(raw));
        }
        let text = std::str::from_utf8(contents).map_err(|_| DiscError::BadKeyFile)?;
        let digits: Vec<u8> = text
            .split(|c: char| c.is_whitespace() || ",;:-\u{feff}".contains(c))
            .map(|piece| piece.trim_start_matches("0x").trim_start_matches("0X"))
            .flat_map(str::chars)
            .map(|c| c.to_digit(16).map(|d| d as u8))
            .collect::<Option<_>>()
            .ok_or(DiscError::BadKeyFile)?;
        if digits.len() != 32 {
            return Err(DiscError::BadKeyFile);
        }
        let mut key = [0; 16];
        for (k, pair) in key.iter_mut().zip(digits.chunks_exact(2)) {
            *k = pair[0] << 4 | pair[1];
        }
        Ok(Key(key))
    }

    /// Unlocks a partition's own key, which its ticket holds encrypted.
    pub(super) fn open_ticket(&self, locked: &[u8; 16], title_id: &[u8; 8]) -> SectorKey {
        let mut iv = [0; 16];
        iv[..8].copy_from_slice(title_id);
        let mut key = *locked;
        cbc_decrypt(&Aes128::new(&self.0.into()), iv, &mut key);
        SectorKey(Aes128::new(&key.into()))
    }
}

/// A partition's key, ready to use.
pub(super) struct SectorKey(Aes128);

fn cbc_decrypt(cipher: &Aes128, iv: [u8; 16], data: &mut [u8]) {
    let mut previous = iv;
    // Several blocks at once: the cipher works on them side by side.
    for chunk in data.chunks_mut(16 * 64) {
        let mut plain = [GenericArray::default(); 64];
        let n = chunk.len() / 16;
        for (p, c) in plain.iter_mut().zip(chunk.chunks_exact(16)) {
            p.copy_from_slice(c);
        }
        cipher.decrypt_blocks(&mut plain[..n]);
        for (p, c) in plain.iter().zip(chunk.chunks_exact_mut(16)) {
            for ((c, p), prev) in c.iter_mut().zip(p).zip(&mut previous) {
                let cipher_byte = *c;
                *c = p ^ *prev;
                *prev = cipher_byte;
            }
        }
    }
}

pub(super) enum SectorFault {
    /// Nothing but zeros where encrypted data belongs.
    Wiped,
    /// No hash matches at all.
    Unreadable,
    Damaged,
}

/// Decrypts a sector in place and checks it against every level of the tree. The data is then at `HASHES..`.
/// `index` counts sectors from the start of the partition's data.
pub(super) fn open_sector(
    key: &SectorKey,
    sector: &mut [u8; SECTOR],
    index: u64,
    h3: &[u8],
) -> Result<(), SectorFault> {
    if is_zero(sector) {
        return Err(SectorFault::Wiped);
    }
    let (hashes, data) = sector.split_at_mut(HASHES);
    let mut iv = [0; 16];
    iv.copy_from_slice(&hashes[IV_AT..IV_AT + 16]);
    cbc_decrypt(&key.0, [0; 16], hashes);
    cbc_decrypt(&key.0, iv, data);

    let good = data
        .chunks_exact(HASHES)
        .zip(hashes.chunks_exact(DIGEST_SIZE))
        .filter(|(block, hash)| sha1(block) == **hash)
        .count();
    if good == 0 {
        return Err(SectorFault::Unreadable);
    }
    let in_group = (index % GROUP_SECTORS as u64) as usize;
    let h1 = &hashes[H1_AT..H1_AT + TABLE];
    let h2 = &hashes[H2_AT..H2_AT + TABLE];
    let tree = good == BLOCKS
        && sha1(&hashes[..BLOCKS * DIGEST_SIZE]) == entry(h1, in_group % 8)
        && sha1(h1) == entry(h2, in_group / 8)
        && group_hash(h3, index / GROUP_SECTORS as u64) == Some(sha1(h2));
    tree.then_some(()).ok_or(SectorFault::Damaged)
}

fn entry(table: &[u8], index: usize) -> Digest {
    let mut d = [0; DIGEST_SIZE];
    d.copy_from_slice(&table[index * DIGEST_SIZE..][..DIGEST_SIZE]);
    d
}

/// The H3 table's entry for a group.
pub(super) fn group_hash(h3: &[u8], group: u64) -> Option<Digest> {
    let at = usize::try_from(group).ok()?.checked_mul(DIGEST_SIZE)?;
    h3.get(at..at.checked_add(DIGEST_SIZE)?)?.try_into().ok()
}

/// Works out a group's H3 hash from its data alone, for formats that leave the hashes out.
pub(super) fn hash_group(data: &[u8]) -> Digest {
    debug_assert_eq!(data.len(), GROUP_DATA);
    let sector_hash = |sector: &[u8]| {
        let mut h0 = Sha1::new();
        for block in sector.chunks(HASHES) {
            h0.update(&sha1(block));
        }
        h0.finish()
    };
    // Long stretches of nothing are common, and always hash the same.
    let mut blank = None;
    let mut h2 = Sha1::new();
    for subgroup in data.chunks(SECTOR_DATA * 8) {
        let mut h1 = Sha1::new();
        for sector in subgroup.chunks(SECTOR_DATA) {
            h1.update(&match is_zero(sector) {
                true => *blank.get_or_insert_with(|| sector_hash(sector)),
                false => sector_hash(sector),
            });
        }
        h2.update(&h1.finish());
    }
    h2.finish()
}

#[cfg(test)]
pub(super) mod seal {
    //! The other direction, for the discs the tests make up.

    use super::*;
    use aes::cipher::BlockEncrypt;

    pub fn cbc_encrypt(key: &[u8; 16], iv: [u8; 16], data: &mut [u8]) {
        let cipher = Aes128::new(key.into());
        let mut previous = iv;
        for block in data.chunks_exact_mut(16) {
            block.iter_mut().zip(previous).for_each(|(b, p)| *b ^= p);
            cipher.encrypt_block(GenericArray::from_mut_slice(block));
            previous.copy_from_slice(block);
        }
    }

    /// Turns a group's data into sectors as they are on a disc, as many as asked for, and gives its H3 hash.
    pub fn seal_group(key: &[u8; 16], data: &[u8], sectors: usize) -> (Vec<u8>, Digest) {
        let h0: Vec<Vec<u8>> = data
            .chunks(SECTOR_DATA)
            .map(|s| s.chunks(HASHES).flat_map(sha1).collect())
            .collect();
        let h1: Vec<Vec<u8>> = h0
            .chunks(8)
            .map(|tables| tables.iter().flat_map(|t| sha1(t)).collect())
            .collect();
        let h2: Vec<u8> = h1.iter().flat_map(|t| sha1(t)).collect();
        let mut out = Vec::new();
        for (i, sector) in data.chunks(SECTOR_DATA).enumerate().take(sectors) {
            let mut hashes = [0; HASHES];
            hashes[..h0[i].len()].copy_from_slice(&h0[i]);
            hashes[H1_AT..H1_AT + TABLE].copy_from_slice(&h1[i / 8]);
            hashes[H2_AT..H2_AT + TABLE].copy_from_slice(&h2);
            cbc_encrypt(key, [0; 16], &mut hashes);
            let mut iv = [0; 16];
            iv.copy_from_slice(&hashes[IV_AT..IV_AT + 16]);
            let mut body = sector.to_vec();
            cbc_encrypt(key, iv, &mut body);
            out.extend(hashes);
            out.extend(body);
        }
        (out, sha1(&h2))
    }

    /// The example in FIPS 197. Its first bytes are enough to tell a swapped order or direction.
    #[test]
    fn published_example() {
        let secret: [u8; 16] = std::array::from_fn(|i| i as u8);
        let mut block: [u8; 16] = std::array::from_fn(|i| i as u8 * 0x11);
        cbc_encrypt(&secret, [0; 16], &mut block);
        assert_eq!(block[..4], [0x69, 0xC4, 0xE0, 0xD8]);
    }

    #[test]
    fn round_trip() {
        let secret = [7; 16];
        for blocks in [1, 63, 64, 65, 200] {
            let plain: Vec<u8> = (0..blocks * 16).map(|i| (i * 31 / 8) as u8).collect();
            let mut data = plain.clone();
            cbc_encrypt(&secret, [9; 16], &mut data);
            assert_ne!(data, plain);
            cbc_decrypt(&Aes128::new(&secret.into()), [9; 16], &mut data);
            assert_eq!(data, plain);
        }
    }
}
