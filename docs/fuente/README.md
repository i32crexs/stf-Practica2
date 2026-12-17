# Fuentes de la memoria

Todo lo necesario para regenerar la memoria de la práctica (`../Memoria Práctica 2 - STF.pdf` y `.docx`).

| Elemento | Contenido |
|---|---|
| `memoria_contenido.md` | Texto de la memoria (Markdown simplificado: `@img`, `@cap`, `@tabcap`) |
| `build_memoria.ps1` | Genera el `.docx` y el `.pdf` con Word a partir del texto y las imágenes |
| `img/` | Capturas de consola, capturas del panel del receptor, diagramas y fotos del montaje |
| `diagrams/` | Diagramas en SVG; `render_diagrams.sh` los convierte a PNG en `img/` |
| `render_console.ps1` | Convierte la salida de consola de un programa en una captura PNG |
| `assets/` | Imágenes de la portada y tipografía Merriweather |

Para regenerar la memoria (requiere Microsoft Word). Se escribe como `../Memoria Práctica 2 - STF (generada).docx` y `.pdf`, sin tocar la memoria entregada:

```powershell
powershell -ExecutionPolicy Bypass -File docs\fuente\build_memoria.ps1
```

> La memoria entregada (`Memoria Práctica 2 - STF`) parte del documento compartido del grupo, con los tres autores en la portada, al que se añadieron las capturas y fotos de la prueba en la placa real. Este directorio conserva el texto y las imágenes de origen y un script que genera una versión equivalente.
