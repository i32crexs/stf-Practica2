# Fuentes de la memoria

Todo lo necesario para regenerar la memoria de la práctica (`../Memoria Práctica 2 - ….pdf` y `.docx`).

| Elemento | Contenido |
|---|---|
| `memoria_contenido.md` | Texto de la memoria (Markdown simplificado: `@img`, `@cap`, `@tabcap`) |
| `build_memoria.ps1` | Genera el `.docx` y el `.pdf` con Word a partir del texto y las imágenes |
| `img/` | Capturas de consola, capturas del panel del receptor, diagramas y fotos del montaje |
| `diagrams/` | Diagramas en SVG; `render_diagrams.sh` los convierte a PNG en `img/` |
| `render_console.ps1` | Convierte la salida de consola de un programa en una captura PNG |
| `assets/` | Imágenes de la portada y tipografía Merriweather |

Para regenerar la memoria (requiere Microsoft Word, escribe en `docs/`):

```powershell
powershell -ExecutionPolicy Bypass -File docs\fuente\build_memoria.ps1
```
