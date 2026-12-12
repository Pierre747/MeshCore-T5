# Garde-fous techniques — M5Stack Tab5

Toute proposition, toute fonctionnalité et tout effet visuel de CORE5 se
mesurent à ces limites avant d'être retenus. Chiffres : fiche officielle
M5Stack (docs.m5stack.com/en/core/Tab5) et journaux série réels de la bêta
(`tools/core5_log.py`).

## Matériel

| Élément | Tab5 (référence C145 / K145) |
| --- | --- |
| Processeur | ESP32-P4NRW32, 2 cœurs RISC-V à 360 MHz (+ cœur basse consommation 40 MHz) ; puce rév. v1.3 sur la Tab5 de Pierre |
| RAM interne | 768 Ko de L2MEM, dont une partie sert de cache ; ~384 Ko libres avant l'interface |
| PSRAM | 32 Mo, 200 MHz, partagée avec l'écran qui y lit son image en permanence |
| Flash | 16 Mo (partition d'application actuelle : 12 Mo ; image CORE5 : ~1,5 Mo) |
| Écran | 5 pouces IPS, 1280 × 720, MIPI-DSI ; dalle ILI9881C, ST7123 ou ST7121 (celle de Pierre : ST7121) ; ~294 ppp |
| Accélérateurs | PPA (2D : rotation, mise à l'échelle, mélange), DMA2D, codec JPEG et H.264 ; aucun GPU 3D |
| Sans fil | ESP32-C6-MINI-1U relié en SDIO (Wi-Fi 6 2,4 GHz, BLE, Thread) ; radio MeshCore prévue sur l'Unit C6L |
| Divers | microSD (SDMMC), RTC RX8130CE, BMI270, INA226, ES8388, caméra SC2356, batterie NP-F550 2S |

## Règles

1. **Pas d'animation plein écran.** LVGL dessine en logiciel : un écran complet
   coûte de l'ordre de 0,3 s. Sur la Tab5, `meshcore_motion_set_animated(false)` :
   aucun fond animé, aucune transition, radar à 2 images/s. Un nouvel effet
   doit rester local, mesuré (`tools/render_profile`) et désactivable.
2. **Une page au repos ne redessine rien.** Un changement de page = un seul
   dessin d'écran. Vérifier avec `render_profile … still app`.
3. **La PSRAM a un débit limité.** L'écran y lit ~105 Mo/s en continu. Un
   éclair cyan = l'écran a manqué de données : réduire les passes en PSRAM
   (rotation par le PPA, pas de copies inutiles).
4. **La RAM interne est rare.** Toute allocation de moins de 4 Ko y va par
   défaut. LVGL alloue en PSRAM (`tab5_lv_mem.c`). Pas de gros tampon en RAM
   interne sans lire la ligne `memory left` du journal ; garder une marge
   pour le Wi-Fi par le C6 et les DMA.
5. **Lisibilité à 294 ppp.** Texte jamais sous 15 px (cible 16 px et plus pour
   le courant) ; zones tactiles d'au moins 60 px, idéalement 80 px.
6. **Rien de bloquant dans la tâche LVGL.** Accès microSD, réseau, calculs
   longs : dans une tâche à part, résultat rendu à l'interface ensuite.
7. **Flash.** L'image doit tenir dans un emplacement OTA (deux emplacements
   d'environ 6 Mo prévus) : budget polices et images en conséquence.
8. **Compatibilité MeshCore** et règles de sécurité de `AGENTS.md` et
   `docs/FIRMWARE_TAB5.md` inchangées.
9. **Mesurer avant et après.** Chaque bêta fournit un journal
   (`core5_log.py`) : images/s, temps par image, charge LVGL, tâches, mémoire.

## Repères mesurés

- 0.9.1 : carte en téléchargement, 2 images/s, tâche LVGL (priorité 1)
  dépassée par les fils de décodage (priorité 5) ; RAM interne 54 Ko
  après la carte. 0.9.2 : priorités inversées, piles des fils en PSRAM,
  dessin de la carte une fois par vue (voir `FIRMWARE_TAB5.md`).
- 0.3.4 : LVGL occupé à 89 %, environ une image toutes les 3 s (rotation par le
  processeur, animations).
- 0.3.5 : LVGL 26 % en moyenne, 60 ms par image (radar), 41 Ko de RAM interne
  restants : corrigé en 0.3.6 (tas LVGL en PSRAM).
