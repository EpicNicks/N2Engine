// Changes to project.n2proj as text, so that what the user wrote stays as it is (docs/scripting-lua.html#native-plugins-add).
/** Where the value of `keys` is in a JSON text: {start, end}, or {inside} with the offset after the '{' that lacks the key */
function findValue(text, keys) {
  let at = 0;
  const space = () => { while (/\s/.test(text[at] ?? '')) ++at; };
  const string = () => {
    const start = at++;
    while (text[at] !== '"') at += text[at] === '\\' ? 2 : 1;
    return JSON.parse(text.slice(start, ++at));
  };
  const skip = () => {
    space();
    if (text[at] === '"') string();
    else if (text[at] === '{' || text[at] === '[') {
      let depth = 0;
      do {
        if (text[at] === '"') { string(); continue; }
        if (text[at] === '{' || text[at] === '[') ++depth;
        if (text[at] === '}' || text[at] === ']') --depth;
        ++at;
      } while (depth > 0);
    } else while (/[^\s,\]}]/.test(text[at] ?? ' ')) ++at;
  };
  const find = ([key, ...rest]) => {
    space();
    if (key === undefined) {
      const start = at;
      skip();
      return { start, end: at };
    }
    if (text[at] !== '{') return null;
    const inside = ++at;
    for (;;) {
      space();
      if (text[at] === '}') return { inside, missing: [key, ...rest], empty: text.slice(inside, at).trim() === '' };
      const name = string();
      space();
      ++at; // the colon
      if (name === key) return find(rest);
      skip();
      space();
      if (text[at] === ',') ++at;
    }
  };
  return find(keys);
}

/**
 * project.n2proj's text with another build.<key> (a text or a list of texts), and nothing else changed: numbers, spaces and
 * the order stay as they are. otherwise: what an error tells the user to do instead
 */
export function withBuildKey(text, key, wantedValue, otherwise) {
  const list = Array.isArray(wantedValue) ? `[${wantedValue.map((name) => JSON.stringify(name)).join(', ')}]` : JSON.stringify(wantedValue);
  const place = findValue(text, ['build', key]);
  if (place === null) throw new Error('build: not an object');
  let changed;
  if (place.start !== undefined) {
    changed = text.slice(0, place.start) + list + text.slice(place.end);
  } else {
    const newline = text.includes('\r\n') ? '\r\n' : '\n';
    const unit = /\n([ \t]+)"/.exec(text)?.[1] ?? '  ';
    // The key goes first in its object, as deep as that object's own keys are
    const depth = place.missing.length === 2 ? 1 : 2;
    const value = place.missing.length === 2 ? `{${newline}${unit.repeat(2)}${JSON.stringify(key)}: ${list}${newline}${unit}}` : list;
    changed = `${text.slice(0, place.inside)}${newline}${unit.repeat(depth)}${JSON.stringify(place.missing[0])}: ${value}`
      + (place.empty ? `${newline}${unit.repeat(depth - 1)}${text.slice(text.indexOf('}', place.inside))}` : `,${text.slice(place.inside)}`);
  }
  // Every other key as it was, or nothing is written
  const wanted = JSON.parse(text);
  wanted.build = { ...wanted.build, [key]: wantedValue };
  if (canonical(JSON.parse(changed)) !== canonical(wanted)) throw new Error(`its "build" could not be edited: ${otherwise}`);
  return changed;
}

export function canonical(value) {
  if (Array.isArray(value)) return `[${value.map(canonical).join()}]`;
  if (value !== null && typeof value === 'object') return `{${Object.keys(value).sort().map((key) => `${JSON.stringify(key)}:${canonical(value[key])}`).join()}}`;
  return JSON.stringify(value);
}
