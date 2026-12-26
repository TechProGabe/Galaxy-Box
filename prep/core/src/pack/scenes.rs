use std::collections::BTreeMap;
use std::fmt;

use super::format::canonical_path;

/// Which scene each source file is stored with, and in what order.
///
/// Text, one file per line: a scene number, a space, a path. The order of the lines is the load order. Blank lines
/// and lines starting with `#` are skipped. A file that several scenes load belongs in scene 0.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct SceneList {
    /// Canonical path to scene and line.
    files: BTreeMap<String, (u32, usize)>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum SceneListError {
    BadLine(usize),
    Repeated { line: usize, path: String },
    NotFound { line: usize, path: String },
}

impl fmt::Display for SceneListError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        match self {
            Self::BadLine(n) => write!(f, "scene list line {n}: expected a number and a path"),
            Self::Repeated { line, path } => {
                write!(f, "scene list line {line}: {path} is already listed")
            }
            Self::NotFound { line, path } => {
                write!(f, "scene list line {line}: {path} isn't in the input")
            }
        }
    }
}

impl std::error::Error for SceneListError {}

impl SceneList {
    pub fn parse(text: &str) -> Result<Self, SceneListError> {
        let mut files = BTreeMap::new();
        for (i, line) in text.lines().enumerate() {
            let (line, number) = (line.trim(), i + 1);
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let (scene, path) = line
                .split_once(' ')
                .and_then(|(s, p)| Some((s.parse().ok()?, canonical_path(p.trim_start())?)))
                .ok_or(SceneListError::BadLine(number))?;
            if files.contains_key(&path) {
                return Err(SceneListError::Repeated { line: number, path });
            }
            files.insert(path, (scene, number));
        }
        Ok(SceneList { files })
    }

    /// The order to add `paths` (canonical, no repeats) to the writer, as scene and index. By scene, then list
    /// order. Files that aren't listed go last in scene 0, by path. The order of `paths` makes no difference.
    pub fn plan(&self, paths: &[String]) -> Result<Vec<(u32, usize)>, SceneListError> {
        let index: BTreeMap<&str, usize> = paths
            .iter()
            .enumerate()
            .map(|(i, p)| (p.as_str(), i))
            .collect();
        let missing = self
            .files
            .iter()
            .filter(|(p, _)| !index.contains_key(p.as_str()))
            .min_by_key(|(_, (_, line))| *line);
        if let Some((path, (_, line))) = missing {
            return Err(SceneListError::NotFound {
                line: *line,
                path: path.clone(),
            });
        }
        let mut plan: Vec<_> = index
            .iter()
            .map(|(p, &i)| {
                let (scene, line) = self.files.get(*p).copied().unwrap_or((0, usize::MAX));
                (scene, line, *p, i)
            })
            .collect();
        plan.sort_unstable();
        Ok(plan.into_iter().map(|(s, _, _, i)| (s, i)).collect())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn plans_by_scene_then_line_then_path() {
        let list = SceneList::parse("# test\r\n2 z\r\n\r\n1 Y\n2 a b\n0 q\n").unwrap();
        let mut paths: Vec<String> = ["z", "n", "a b", "y", "c", "q"].map(String::from).into();
        let order = |paths: &[String]| -> Vec<(u32, String)> {
            let plan = list.plan(paths).unwrap();
            plan.iter().map(|&(s, i)| (s, paths[i].clone())).collect()
        };
        let first = order(&paths);
        let text: Vec<_> = first.iter().map(|(s, p)| format!("{s} {p}")).collect();
        assert_eq!(text, ["0 q", "0 c", "0 n", "1 y", "2 z", "2 a b"]);
        paths.reverse();
        assert_eq!(order(&paths), first);
    }

    #[test]
    fn errors() {
        for bad in ["x", "x y", "1", "-1 a", "1 /a"] {
            assert_eq!(SceneList::parse(bad), Err(SceneListError::BadLine(1)));
        }
        let e = SceneList::parse("1 a\n2 A").unwrap_err();
        assert!(matches!(e, SceneListError::Repeated { line: 2, .. }));
        let e = SceneList::parse("1 a").unwrap().plan(&[]).unwrap_err();
        assert!(matches!(e, SceneListError::NotFound { line: 1, .. }));
    }
}
