# Gerar o pen-drive de teste do iDrive 7

Use este procedimento para atualizar **Mapas no painel** no branch
`claude/eager-planck-5ul1fa`. A mgu Store deve continuar encontrando o catálogo em
**`mgu-repo/mapa-cluster-inteiro-teste/catalog.json`**. Mantenha esse caminho,
inclusive o sufixo `-teste`, ao trocar a versão.

## 1. Escolha o que recompilar

Use como base o último ZIP entregue ao carro e seu arquivo `.sha256`.
O exemplo parte da **0.11.10** (commit `94212629`). Em um clone novo,
copie os dois arquivos para `release/out/`, pois essa pasta é ignorada pelo Git.

| O que mudou desde o ZIP anterior | Escopo | App | waze-on-cluster | cluster-render |
| --- | --- | --- | --- | --- |
| Só o app, como textos, música ou layout em JavaScript | `app` | 0.11.11 | 0.19.207 | 0.10.154 |
| Serviço de mapas, como o card em C++ | `mapas` | 0.11.11 | 0.19.208 | 0.10.154 |
| Renderizador, sua configuração ou código compartilhado | `completo` | 0.11.11 | 0.19.208 | 0.10.155 |

As linhas são alternativas para uma mesma atualização. A receita incrementa
o último número de cada componente recompilado e copia os demais pacotes
byte a byte. Se o branch já trouxe uma versão oficial maior que a do ZIP
(por exemplo, 0.20.0 depois de 0.19.210), a contagem segue dela (0.20.1),
para a Store não oferecer a oficial no lugar. Se houver dúvida sobre dependências nativas, use `completo`.
Se o carro já tiver uma versão superior, localize primeiro o ZIP correspondente.

O número de partida vem do catálogo do pen-drive. Por exemplo, o manifesto do
app em `94212629` ainda contém `0.11.0`. Siga o [CONTRIBUTING](../CONTRIBUTING.md)
e mantenha os números do branch intactos. As versões e as dependências
`next` serão resolvidas em uma cópia temporária.

## 2. Confira o código

Na raiz do repositório, use Linux com Bash, Git, tar, Node.js 22, Python 3
e os utilitários `cmp`, `sed` e `sha256sum`. Para recompilar os nativos,
tenha GNU Make e Docker com
suporte a `linux/amd64` e acesso às imagens e dependências do Cargo.
O app usa o SDK da própria central durante a instalação.

Confira as mudanças desde o commit do ZIP anterior. Inclua no Git todas as
alterações que devem entrar no pacote, inclusive os arquivos gerados e as
notas em `## Unreleased`. O empacotador lê o conteúdo de `HEAD` e exige
que `git status --porcelain` esteja vazio.

```bash
git status -sb
git diff --stat 94212629 HEAD -- apps/robertn_waze_cluster native release tools
node release/test/release_test.js
(cd apps/robertn_waze_cluster && node tools/test_control.js && node tools/test_dashboard.js)
```

Para alterações nativas, rode também `make -C native/waze-on-cluster test`
e, se o renderizador mudou, `make -C native/cluster-render test` em um ambiente
com as dependências de teste. Corrija eventuais falhas antes de empacotar.

## 3. Gere o ZIP

Execute **um** dos exemplos na raiz, trocando `0.11.10` pela versão do ZIP
anterior. Para atualizar só o app, use o primeiro comando.

```bash
bash release/pendrive.sh 0.11.10 app
```

Para incluir o serviço de mapas, use `bash release/pendrive.sh 0.11.10 mapas`.
Para recompilar os três componentes, use `bash release/pendrive.sh 0.11.10 completo`.

O [script](pendrive.sh) verifica o SHA-256 do ZIP anterior, exporta o commit
em uma pasta temporária e usa `release/release.js` para preparar as versões
e compilar. Ele preserva `map_rd = 1` e o limite de 5.500 KiB/s deste carro,
confere as dependências, os tamanhos, os hashes e o conteúdo do ZIP. A pasta
temporária é removida ao sair. Nada é publicado no GitHub ou gravado no USB.

O catálogo identifica o commit temporário do build. O arquivo `.commit`
ao lado do ZIP guarda a revisão original do branch. No próximo ciclo,
use esse hash no lugar de `94212629` na comparação do passo 2.
Se a resolução de `next` falhar após atualizar o repositório original,
confira as dependências dos manifestos antes de repetir o procedimento.

## 4. Verifique e instale

O exemplo acima gera três arquivos em `release/out/`. Confira o resultado antes de copiar.

```bash
(
  cd release/out
  arquivo=pendrive-0.11.11-mapa-cluster-inteiro-teste.zip
  sha256sum -c "$arquivo.sha256" && python3 -m zipfile -l "$arquivo"
)
```

O ZIP deve conter, dentro da mesma pasta, `catalog.json`, o ícone PNG e
três pacotes `.tgz`. Guarde o ZIP, o SHA-256 e o commit para a próxima
atualização. Se a versão já existir, o script para sem sobrescrever os
arquivos. Use o último ZIP validado como base para avançar a numeração.

1. Extraia o ZIP na raiz do pen-drive, substituindo apenas a pasta
   `mapa-cluster-inteiro-teste` dentro de `mgu-repo`. Preserve as demais fontes.
2. Confira se o catálogo fica diretamente em
   `mgu-repo/mapa-cluster-inteiro-teste/catalog.json`, sem pasta de versão.
3. Com o carro estacionado, abra a **mgu Store** e atualize **Maps on cluster**
   e as dependências oferecidas. Confira a versão instalada. Se a atualização
   não aparecer, compare a fonte USB e as versões do catálogo com as do carro.
