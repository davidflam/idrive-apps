#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Local iDrive 7 USB build. See PENDRIVE.md for scope and prerequisites.
set -euo pipefail
if [[ $# != 2 || ! $1 =~ ^[0-9]+[.][0-9]+[.][0-9]+$ ]]; then
  echo "Uso: bash release/pendrive.sh VERSÃO_ANTERIOR app|mapas|completo" >&2
  exit 2
fi
BASE=$1
ESCOPO=$2
cd "$(git rev-parse --show-toplevel)"
test -z "$(git status --porcelain)" || { echo 'Há mudanças fora do commit.' >&2; exit 1; }
case "$ESCOPO" in
    app)       ids=(robertn_waze_cluster) ;;
    mapas)     ids=(waze-on-cluster robertn_waze_cluster) ;;
    completo)  ids=(cluster-render waze-on-cluster robertn_waze_cluster) ;;
    *) echo 'Escopo inválido'; exit 1 ;;
esac
out="$PWD/release/out"
anterior="pendrive-$BASE-mapa-cluster-inteiro-teste.zip"
(cd "$out" && sha256sum "$anterior" | cmp - "$anterior.sha256") || {
  echo 'Confira o ZIP anterior e o arquivo .sha256.' >&2; exit 1
}
origem=$(git rev-parse HEAD)
tmp=$(mktemp -d "$out/.usb.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
export TMPDIR="$tmp"
echo "Cópia de trabalho em $tmp"
git archive "$origem" | tar -x -C "$tmp"
cd "$tmp"
git init -q
python3 -I - "$out/$anterior" "$BASE" "${ids[@]}" <<'PY'
import json, sys, zipfile
from pathlib import Path
prefix = 'mgu-repo/mapa-cluster-inteiro-teste/'
with zipfile.ZipFile(sys.argv[1]) as z:
    old = json.loads(z.read(prefix + 'catalog.json'))
versions = {c['id']: c['version'] for c in old['components']}
assert old['schema'] == 2 and len(old['components']) == 3
assert set(versions) == {'robertn_waze_cluster', 'waze-on-cluster', 'cluster-render'}
assert versions['robertn_waze_cluster'] == sys.argv[2]
# An official release merged since then may be ahead of the last ZIP: the
# Store offers the higher version, so count from there.
number = lambda v: tuple(map(int, v.split('.')))
tree = {i: json.loads(Path(p).read_text())['version'] for i, p in {
    'robertn_waze_cluster': 'apps/robertn_waze_cluster/package/package.json',
    'waze-on-cluster': 'native/waze-on-cluster/component.json',
    'cluster-render': 'native/cluster-render/component.json'}.items()}
for key in versions:
    if key not in sys.argv[3:] and number(tree[key]) > number(versions[key]):
        sys.exit(f'{key} {versions[key]} ficou atrás da versão oficial {tree[key]}. Use o escopo completo.')
for key in sys.argv[3:]:
    series, patch = max(versions[key], tree[key], key=number).rsplit('.', 1)
    versions[key] = series + '.' + str(int(patch) + 1)
target = Path(sys.argv[1]).with_name('pendrive-' + versions['robertn_waze_cluster'] + '-mapa-cluster-inteiro-teste.zip')
if any(Path(str(target) + suffix).exists() for suffix in ('', '.sha256', '.commit')):
    sys.exit(f'Versão já existente. Confira a base antes de continuar: {target}')
Path('.git/usb.json').write_text(json.dumps(versions))
print(versions)
PY
node <<'JS'
const fs = require('node:fs');
const { components, writePlan } = require('./release/release.js');
const v = JSON.parse(fs.readFileSync('.git/usb.json'));
const deps = { robertn_waze_cluster: 'waze-on-cluster', 'waze-on-cluster': 'cluster-render' };
const steps = components().filter(c => Object.hasOwn(v, c.id)).map(c => {
    const dep = deps[c.id];
    return { c, version: v[c.id], resolved: dep ? { [dep]: v[dep] } : {} };
});
if (steps.length !== 3) throw Error('Conferir os componentes da versão');
writePlan(process.cwd(), steps);
JS
sed -i 's/^map_rd = 0$/map_rd = 1/' native/cluster-render/cluster-render.conf
grep -qx 'map_rd = 1' native/cluster-render/cluster-render.conf
grep -qx 'upload_kb_per_s = 5500' native/cluster-render/cluster-render.conf
git add .
git -c user.name=build -c user.email=build@example.com commit -qm "USB from $origem"
node release/release.js build "${ids[@]}"
python3 -I - "$out" "$anterior" "$origem" <<'PY'
import hashlib, io, json, sys, tarfile, zipfile
from pathlib import Path
out, previous, source = Path(sys.argv[1]), sys.argv[2], sys.argv[3]
prefix = 'mgu-repo/mapa-cluster-inteiro-teste/'
build = Path('release/out')
versions = json.loads(Path('.git/usb.json').read_text())
app = 'robertn_waze_cluster'
target = out / ('pendrive-' + versions[app] + '-mapa-cluster-inteiro-teste.zip')
catalog = json.loads((build / 'catalog.json').read_text())
entries = {c['id']: c for c in catalog['components']}
files = {}
def sha(data):
    return hashlib.sha256(data).hexdigest()

with zipfile.ZipFile(out / previous) as old:
    for c in json.loads(old.read(prefix + 'catalog.json'))['components']:
        key = c['id']
        if key not in entries:
            entries[key] = c
            name = c['artifact']['name']
            files[name] = old.read(prefix + name)
assert set(entries) == set(versions)
for key, c in entries.items():
    a = c['artifact']
    name = a['name']
    assert c['version'] == versions[key] and 'ID7' in c['mguHmi']
    assert name == key + '@' + versions[key] + '.tgz'
    if name not in files:
        files[name] = (build / name).read_bytes()
    assert len(files[name]) == a['size'] and sha(files[name]) == a['sha256']
    assert 'next' not in c.get('requires', {}).values()
    with tarfile.open(fileobj=io.BytesIO(files[name]), mode='r:gz') as tar:
        manifest = json.load(tar.extractfile('mgu-app.json' if key == app else 'component.json'))
        assert (manifest['id'], manifest['version']) == (key, versions[key])
        if key == 'cluster-render':
            config = tar.extractfile('files/cluster-render.conf').read().splitlines()
            assert b'map_rd = 1' in config and b'upload_kb_per_s = 5500' in config
assert entries[app]['requires']['waze-on-cluster'] == versions['waze-on-cluster']
assert entries['waze-on-cluster']['requires']['cluster-render'] == versions['cluster-render']
icon = entries[app]['icon']
assert icon == app + '.png'
files[icon] = (build / icon).read_bytes()
assert sha(files[icon]) == entries[app]['iconSha256']
catalog['components'] = [entries[k] for k in sorted(entries)]
files['catalog.json'] = json.dumps(catalog, ensure_ascii=False, indent=2).encode() + b'\n'
with zipfile.ZipFile(target, 'x', zipfile.ZIP_DEFLATED) as z:
    for name, data in files.items():
        z.writestr(prefix + name, data)
with zipfile.ZipFile(target) as z:
    assert z.testzip() is None and len(z.namelist()) == 5
    for name, data in files.items():
        assert z.read(prefix + name) == data
Path(str(target) + '.sha256').write_text(sha(target.read_bytes()) + '  ' + target.name + '\n')
Path(str(target) + '.commit').write_text(source + '\n')
print(target)
PY
