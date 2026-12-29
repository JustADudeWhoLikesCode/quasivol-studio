// Which volumes are in a folder: numbered files that belong together are one
// animation, everything else stands for itself. No page is needed for this.

// files: the names in the folder. Gives [{ path, name, count, first, last }], the
// longest animation first. path is what the program opens.
export function volumeSets(folder, files) {
  const at = folder.replace(/[\\/]$/, "") + "/", sets = new Map(), zips = new Map(), out = [];
  const add = (map, key, make, name, a, b) => {
    const s = map.get(key) || { ...make(), names: [], first: a, last: b };
    s.names.push(name); s.first = Math.min(s.first, a); s.last = Math.max(s.last, b);
    map.set(key, s);
  };
  for (const n of files) {
    if (n.startsWith(".")) continue;
    // The last number in a name is the frame, as in the program.
    const one = /^(.*?)(\d+)(\D*\.vdb)$/i.exec(n), many = /^(.*?)(\d+)-(\d+)\.zip$/i.exec(n);
    if (one) add(sets, one[1] + "/" + one[3], () => ({ name: `${one[1]}${"#".repeat(one[2].length)}${one[3]}` }), n, +one[2], +one[2]);
    else if (many) add(zips, many[1], () => ({ name: `${many[1]}${"#".repeat(many[2].length)}.vdb`, zipped: true }), n, +many[2], +many[3]);
    else if (/\.(vdb|zip)$/i.test(n)) out.push({ path: at + n, name: n, count: 1, first: 1, last: 1 });
  }
  const frames = new Set();
  for (const s of sets.values()) {
    if (s.names.length === 1) { out.push({ path: at + s.names[0], name: s.names[0], count: 1, first: s.first, last: s.last }); continue; }
    frames.add(s.name.replace(/#+/, "#"));
    out.push({ path: at + s.name, name: s.name, count: s.names.length, first: s.first, last: s.last });
  }
  // ZIP files of an animation whose single frames are there too say nothing new.
  for (const s of zips.values()) if (!frames.has(s.name.replace(/#+/, "#"))) out.push({ path: at + s.name, name: s.name, count: s.last - s.first + 1, first: s.first, last: s.last, zipped: true });
  return out.sort((a, b) => b.count - a.count || (a.name < b.name ? -1 : 1));
}
// The folder that a chosen path is in, or the path itself if it is a folder.
export const folderOfVolumes = path => /\.(vdb|zip)$/i.test(path) ? path.replace(/[\\/][^\\/]*$/, "") : path;
