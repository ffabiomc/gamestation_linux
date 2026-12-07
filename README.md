# GameStation Linux

GameStation para Linux em C++17, GTK 4 e SDL2. A tela inicial baixa o mesmo
[catálogo SNES publicado para Android](https://github.com/ffabiomc/gamestation/releases/tag/catalogo-snes-1.0.0),
confere o SHA-256 e extrai os arquivos para o diretório de dados do usuário.
Nas próximas aberturas, capas, busca e descrições usam o catálogo local.
A execução dos jogos e a importação de ROMs próprias ainda serão integradas.

## Compilar no Fedora

```sh
sudo dnf install gcc-c++ cmake pkgconf-pkg-config gtk4-devel SDL2-devel libcurl-devel libarchive-devel json-glib-devel
cmake -S . -B build
cmake --build build
./build/gamestation
```

No Debian ou Ubuntu, instale `build-essential cmake pkg-config libgtk-4-dev libsdl2-dev libcurl4-openssl-dev libarchive-dev libjson-glib-dev`
pelo APT e execute os mesmos comandos de compilação.

## Controles

O Jogador 1 começa no teclado. O Jogador 2 começa desativado. Selecione
o joystick USB no menu do jogador desejado. Nesta etapa, o app lista controles
com mapeamento GameController no SDL2. Use a tela para conferir a resposta
do direcional, do analógico esquerdo e dos botões de cada jogador.

| SNES | Teclado |
| --- | --- |
| Direcional | Setas |
| B / A | Z / X |
| Y / X | A / S |
| L / R | Q / W |
| Start | Enter |
| Select | Shift direito |
| Menu | Esc |

Clique em uma tecla para remapear a ação. Se a nova tecla já estiver em uso,
as duas ações trocam de tecla. **Restaurar teclas padrão** recupera a tabela acima.
As atribuições e teclas são salvas em `$XDG_CONFIG_HOME/gamestation/controls.ini`
ou, por padrão, `~/.config/gamestation/controls.ini`.

## Pacotes para Linux

As [releases](https://github.com/ffabiomc/gamestation_linux/releases) disponibilizam
pacotes para x86_64. A primeira versão é uma prévia do catálogo e dos controles.

- **Fedora 44:** `sudo dnf install ./gamestation-*.rpm`
- **Ubuntu 24.04:** `sudo apt install ./gamestation_*.deb`
- **AppImage:** use `chmod +x GameStation-*-x86_64.AppImage` e execute o arquivo.
  Se o sistema estiver sem FUSE, execute com `--appimage-extract-and-run`.
  A base de compilação do AppImage é o Ubuntu 24.04.

O GitHub Actions compila os três pacotes e publica uma release com
`SHA256SUMS` quando a versão de `CMakeLists.txt` ainda não está publicada.
