# GameStation Linux

Primeira etapa do GameStation para Linux em C++17, GTK 4 e SDL2. Esta versão
abre a tela de configuração e teste de controles SNES. A biblioteca de ROMs,
o instalador do catálogo offline e a emulação ainda serão integrados.

## Compilar no Fedora

```sh
sudo dnf install gcc-c++ cmake pkgconf-pkg-config gtk4-devel SDL2-devel
cmake -S . -B build
cmake --build build
./build/gamestation
```

No Debian ou Ubuntu, instale `build-essential cmake pkg-config libgtk-4-dev libsdl2-dev`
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
