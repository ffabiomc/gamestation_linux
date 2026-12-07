# GameStation Linux

GameStation para Linux em C++17, GTK 4 e SDL2. A tela inicial baixa o mesmo
[catálogo SNES publicado para Android](https://github.com/ffabiomc/gamestation/releases/tag/catalogo-snes-1.0.0),
confere o SHA-256 e extrai os arquivos para o diretório de dados do usuário.
Nas próximas aberturas, capas, busca e descrições usam o catálogo local.
O botão **Jogar** abre a ROM local em uma janela do Snes9x, em um processo separado da interface. Use **Esc**
(com o teclado atribuído) ou feche a janela para voltar ao catálogo.
O app preserva os saves internos dos jogos com SRAM ao fechar a partida.
**Continuar** recupera o ponto salvo mais recente. Ao sair normalmente, o
GameStation salva o estado atual. **F5** grava um estado manual e **F9** recupera
esse estado. **F11** alterna a tela cheia durante o jogo. Para já começar assim,
marque **Abrir em tela cheia** nos detalhes. A importação de ROMs próprias
ainda será integrada.

O núcleo incluído é o [Snes9x 1.63](https://github.com/snes9xgit/snes9x/tree/1.63),
distribuído sob sua licença para uso não comercial. A licença acompanha os pacotes.

## Compilar no Fedora

```sh
sudo dnf install gcc-c++ cmake git make pkgconf-pkg-config gtk4-devel SDL2-devel libcurl-devel libarchive-devel json-glib-devel
cmake -S . -B build
cmake --build build
./build/gamestation
```

No Debian ou Ubuntu, instale `build-essential cmake git pkg-config libgtk-4-dev libsdl2-dev libcurl4-openssl-dev libarchive-dev libjson-glib-dev`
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
pacotes para x86_64. Os pacotes incluem o núcleo de emulação SNES.

- **Fedora 44:** `sudo dnf install ./gamestation-*.rpm`
- **Ubuntu 24.04:** `sudo apt install ./gamestation_*.deb`
- **AppImage:** use `chmod +x GameStation-*-x86_64.AppImage` e execute o arquivo.
  Se o sistema estiver sem FUSE, execute com `--appimage-extract-and-run`.
  A base de compilação do AppImage é o Ubuntu 24.04.

O GitHub Actions compila os três pacotes e publica uma release com
`SHA256SUMS` quando a versão de `CMakeLists.txt` ainda não está publicada.
