# Firmware Tab5 — bêta écran

Le dossier `firmware/` construit CORE5 pour le **M5Stack Tab5** (ESP32-P4) avec
ESP-IDF. Les écrans et l’application sont exactement ceux du simulateur
(`src/ui`, `src/app`) ; seul ce qui touche la carte est propre au firmware
(`firmware/main/tab5_*.c`).

## Ce qui est réel, ce qui est simulé

| Réel sur la Tab5 | Encore simulé ou absent |
| --- | --- |
| Écran 5" 1280 × 720 (tourné de 90°, comme le firmware de M5Stack) | Le réseau maillé : contacts, messages, radio (le module Unit C6L vient à l’étape suivante) |
| Tactile (GT911 ou ST7123, détecté au démarrage) | Le Wi-Fi (il passe par l’ESP32-C6 de la Tab5) : Options › Wi-Fi est indisponible |
| Rétroéclairage (Options › Affichage) | Le son, la batterie, l’horloge RTC, la caméra |
| Carte microSD : réglages, sauvegardes, journaux, tuiles de carte déjà présentes | Les clés API restent en mémoire vive (pas encore de NVS chiffrée) |
| Module GPS sur le M5-Bus : position sur la carte, heure UTC | |

Les trois écrans livrés avec la Tab5 sont reconnus : ILI9881C + GT911 (premières
Tab5), ST7123 et ST7121 (Tab5 plus récentes).

## 1. Installer ESP-IDF 5.5 (une fois)

Sur CachyOS / Arch :

```fish
sudo pacman -S --needed git wget flex bison gperf python cmake ninja ccache dfu-util libusb
mkdir -p ~/esp; cd ~/esp
git clone -b v5.5.6 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf; ./install.sh esp32p4
```

Puis, dans chaque nouveau terminal où tu compiles (Fish) :

```fish
. ~/esp/esp-idf/export.fish
```

Le port série de la Tab5 apparaît en `/dev/ttyACM0`. S’il est refusé :
`sudo usermod -aG uucp $USER`, puis ferme et rouvre ta session.

## 2. Sauvegarder le firmware d’origine (recommandé)

Avant le premier flash, garde une copie complète de la mémoire (16 Mo, quelques
minutes) :

```fish
python -m esptool --chip esp32p4 -p /dev/ttyACM0 read-flash 0 0x1000000 ~/tab5-origine.bin
```

Pour revenir au firmware d’origine plus tard :
`python -m esptool --chip esp32p4 -p /dev/ttyACM0 write-flash 0 ~/tab5-origine.bin`
(M5Burner propose aussi le firmware d’usine). Aucune étape ne touche aux eFuses :
tout est réversible.

La même commande affiche la **révision de la puce** (`Chip is ESP32-P4 (revision
v1.x)`). Le firmware est construit pour les révisions 1.x, comme les exemples
Tab5 d’Espressif. Si elle indiquait v3.x, mets
`CONFIG_ESP32P4_SELECTS_REV_LESS_V3=n` dans `firmware/sdkconfig.defaults`,
supprime `firmware/sdkconfig` et recompile.

## 3. Compiler et flasher

```fish
cd ~/MeshCore-T5/firmware
idf.py set-target esp32p4     # la première fois seulement
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

Le premier `build` télécharge les pilotes d’écran et de tactile
(`main/idf_component.yml`). `Ctrl+]` quitte le moniteur. Si le flash ne démarre
pas : maintiens BOOT, appuie sur RESET, relâche BOOT, puis relance la commande.

Au démarrage, le moniteur affiche notamment :

```
I (…) core5: CORE5 0.3.0, bêta écran (données simulées)
I (…) tab5: M5-Bus 5 V on
I (…) tab5: screen: ST7123
I (…) tab5: panel 720x1280 ready
I (…) tab5-lvgl: LVGL 1280x720 (turned 90°), buffers in PSRAM
I (…) tab5-gps: listening: RX G7, TX G6, 115200 bauds
I (…) core5: ready: ST7123, microSD mounted
```

## 4. Carte microSD (facultative)

FAT32. CORE5 y crée `core5/config/prefs.txt` (Options), `core5/backup/`
(sauvegardes), `core5/logs/` (journaux) et lit les tuiles de carte de
`core5/maps` et `core5/cache` (docs/MAPS.md). Sans carte, tout fonctionne, mais
les réglages sont oubliés à l’extinction. La carte n’est jamais formatée par
CORE5.

## 5. Module GPS (M5Stack GPS v2.1)

- Interrupteurs du module : **2 et 7 sur ON**, tous les autres sur OFF.
- Liaison : la Tab5 reçoit sur **G7** et émet sur **G6**, 115 200 bauds, 8N1,
  NMEA 0183. Le firmware allume le **5 V du M5-Bus** au démarrage.
- Options › Système › GPS dit ce que fait le module : aucun module, recherche
  des satellites, position reçue (avec satellites et HDOP), ou muet. Le
  premier fix recentre la carte et le réticule GPS apparaît.
- Avec « Heure automatique » (Options › Horloge et heure), l’horloge suit
  l’heure UTC du GPS, dans le fuseau choisi.
- Sans GPS ni heure réglée à la main, l’horloge reste sur une heure fictive.

Le module se monte tablette éteinte.

## 6. Quoi tester, quoi me renvoyer

La liste détaillée est dans [VERIFICATION_TAB5.md](VERIFICATION_TAB5.md). En
priorité :

1. L’image : nette, dans le bon sens (si elle est à l’envers dans ta prise en
   main habituelle, dis-le : c’est une ligne à changer), couleurs justes.
2. Le doigt : chaque bouton répond là où tu touches, le défilement suit.
3. La fluidité : accueil, radar, carte, défilement des listes.
4. Options : rétroéclairage, veille, verrouillage, thème nocturne, clavier.
5. GPS : l’état dans Options › Système › GPS, le fix, la position sur la carte.

Renvoie-moi les lignes du moniteur (surtout celles en `W` et `E`) et une photo
de l’écran si quelque chose cloche.

## Décisions de sécurité (adoptées le 9 décembre 2026)

Elles guident les étapes à venir ; rien de tout cela n’est encore en place dans
la bêta écran.

1. **Secrets dans la NVS chiffrée par HMAC** (clés CARTO et Geoapify, mot de
   passe Wi-Fi, clés de canaux). Le schéma HMAC d’ESP-IDF chiffre la NVS sans
   chiffrement de la flash ; il grave un seul bloc eFuse, de façon
   irréversible mais sans verrouiller la Tab5, qui reste reflashable par USB.
   Ce bloc n’est gravé qu’avec l’accord explicite du propriétaire, au moment
   de l’activer, avec la commande documentée ici.
2. **La carte microSD par défaut pour tout le reste** : tuiles et cache,
   réglages non sensibles, journaux, historique, images de mise à jour. Les
   secrets n’y vont qu’en sauvegarde chiffrée par une phrase de passe tapée à
   l’export et à l’import ; jamais en clair.
3. **Mises à jour signées en RSA-3072, sans secure boot matériel**
   (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`) : la Tab5 refuse toute image
   non signée par la clé du projet, et revient à l’ancienne version si la
   nouvelle ne démarre pas (rollback d’ESP-IDF, sans eFuse). ECDSA est écarté :
   Espressif le déconseille sur le P4 (erratum ECDSA_DS-837 sur les révisions
   1.x). La clé privée est générée et gardée hors ligne par le propriétaire,
   avec une copie de secours ; elle n’entre jamais dans le dépôt ni dans la
   machine de compilation, et la signature se fait à part
   (`idf.py secure-sign-data`).
4. **Pas de secure boot ni de chiffrement de la flash** pour l’instant. À
   reconsidérer seulement si CORE5 était installé sur des appareils confiés à
   d’autres personnes.

Dans tous les cas, aucune clé n’apparaît dans les journaux, même partiellement.

## Construction hors ligne (sans le registre de composants)

Là où `components.espressif.com` n’est pas joignable, les pilotes peuvent être
fournis à la main : `IDF_COMPONENT_MANAGER=0`, et
`idf.py -D EXTRA_COMPONENT_DIRS=<dossier>` où `<dossier>` contient
`esp_lcd_ili9881c`, `esp_lcd_touch`, `esp_lcd_touch_gt911`, `esp_io_expander`,
`esp_io_expander_pi4ioe5v6408` (dépôt esp-bsp), `esp_lcd_st7123`,
`esp_lcd_touch_st7123` et `cmake_utilities` (dépôt esp-iot-solution). Sans le
gestionnaire, il faut ajouter `esp_lcd_touch` aux `REQUIRES` de
`esp_lcd_touch_st7123` et `esp_io_expander` à ceux de
`esp_io_expander_pi4ioe5v6408`. C’est ainsi que la construction a été vérifiée
(ESP-IDF v5.5.6).

Depuis la 0.5.0 (Wi-Fi par l’ESP32-C6), le même dossier contient aussi
`esp_hosted` (3.0.10) et `esp_wifi_remote` (1.6.5), copiés depuis le registre
sous ces noms simples. Les options du Wi-Fi sont dans `sdkconfig.defaults` :
cible C6, bus SDIO, préréglage « M5Stack Tab5 » d’ESP-Hosted (broches 8 à 13,
reset sur GPIO 15), démarrage par CORE5 une fois le C6 alimenté (expandeur
0x44, P0), tampons lwIP/Wi-Fi et contextes TLS en PSRAM. Un `sdkconfig` déjà
généré garde ses anciennes valeurs : le supprimer pour qu’elles s’appliquent.

Ligne de reset du C6 : GPIO 15 est l’EN du C6, niveau haut = C6 en
marche, bas = C6 en reset (ESPHome : `active_high: true` ; ESP-Hosted 1.4.0
du firmware d’usine laisse aussi la ligne haute, son option
`RESET_ACTIVE_LOW` étant sans effet à cause d’un `#ifdef`). La 0.5.1 l’avait
inversée à tort. CORE5 garde sa propre fonction de reset à l’édition de
liens (`-Wl,--wrap=eh_host_port_reset_slave`, voir
`firmware/main/CMakeLists.txt` et `tab5_wifi.c`) pour journaliser le niveau
lu sur l’alimentation du C6 (expandeur 0x44, P0) et sur les lignes SDIO
avant, pendant et après le reset (`wifi: C6 check …`). Si une future version
d’ESP-Hosted renomme cette fonction, le remplacement ne s’applique plus sans
erreur de compilation : ces lignes disparaîtraient alors du journal. Le C6
est alimenté dès le début de `app_main`, comme dans le firmware d’usine.

## Depuis la 0.5.3

- **Mots de passe Wi-Fi** : `/sdcard/core5/wifi.bin`, chiffré en AES-256-GCM
  (`src/app/meshcore_wifi_file.c`, testé sur PC avec un faux chiffrement ;
  la clé AES vit dans la NVS de la Tab5, `core5`/`wifi_key`, créée au premier
  usage). Sans carte : mémoire vive. La NVS n'étant pas chiffrée (pas d'eFuse
  pour l'instant), qui a la Tab5 *et* la carte peut relire les mots de passe.
- **Heure réseau** : 5 s après chaque connexion Wi-Fi, SNTP
  (`fr.pool.ntp.org`, puis toutes les heures) ; `sntp_sync_time()` est
  remplacée pour appliquer l'heure dans le fil LVGL, Tab5 puis C6L
  (`meshcore_companion_request_clock`), seulement si l'heure est automatique.
- **Écrans bleus** : l'avertissement « underrun » du pilote DPI passe par
  `esp_rom_printf`, donc par l'UART0 seulement. `tab5_romlog.c` installe un
  second canal ROM qui recopie ces messages dans le journal USB et compte les
  underruns (ligne `display underruns`). Le DMA de l'écran (DW-GDMA) reçoit la
  priorité de lecture maximale sur le bus AXI.
- **Mémoire interne** : `MESHCORE_PSRAM_BSS` (`src/app/meshcore_attr.h`)
  place le modèle, le journal de bord et l'état de la carte en PSRAM
  (`CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`), et ESP-Hosted y met ses
  tampons (`CONFIG_EH_HOST_PORT_DMA_PREFER_SPIRAM`) : environ 120 Ko d'internes
  libérés.

## Depuis la 0.6.0

- **Caméra avant** (`firmware/main/tab5_camera.c`) : capteur SC202CS sur le
  bus MIPI-CSI, détecté automatiquement comme dans le firmware d'usine ;
  `esp_video` sort du RGB565 1280×720 par l'ISP. Le PPA découpe le carré
  central : aperçu miroir de 225 px dans l'onglet Scanner, image de 450 px
  pour le décodage. La caméra ne tourne que quand le scanner est affiché.
  Tâche à pile en PSRAM (8 Ko, cœur 1), tampons vidéo en PSRAM.
- **QR codes** : bibliothèque quirc (`third_party/quirc`), enveloppée par
  `src/app/meshcore_qr_reader.c` ; un code vu en miroir est relu retourné.
  Les textes non imprimables ou trop longs sont refusés. Testé sur PC avec des
  codes générés (droits, miroir, bruités).
- **Emoji** : 172 emoji Noto (Apache-2.0) en 24 px (textes) et 36 px
  (clavier), images ARGB8888 en flash (≈ 1,26 Mo), affichées par la police de
  secours `imgfont` de LVGL : aucune RAM interne utilisée. Les variantes
  (FE0F, ZWJ, couleurs de peau) sont invisibles. Clavier : touche 😀, 6 pages
  de 30. Les champs Wi-Fi et carte n'ont pas la touche.
- **Recentrage GPS** (`src/app/meshcore_geo_filter.c`) : à l'arrêt
  (< 4 km/h), les positions sont moyennées ; le point affiché ne bouge que si
  la moyenne dérive de plus de la moitié du rayon de bruit (HDOP × 4 m, entre
  5 et 30 m). Deux sauts isolés sont ignorés, trois de suite valent un
  déplacement.
- **Rotation de l'écran** : après un transfert PPA perdu, la rotation passe au
  processeur puis le PPA est réessayé toutes les 15 s, 3 fois au plus.
- **0.6.1** : la priorité AXI 8 donnée au DMA2D en 0.6.0 faisait planter la
  Tab5 en quelques secondes (les caches du processeur, servis en dernier,
  dépassaient leur délai : « access fault » sur des adresses valides). Le
  DMA2D est remis à 0, écrit explicitement car un reset logiciel garde ces
  registres. Seul l'écran (DW-GDMA, lecture) garde la priorité 15.

## Depuis la 0.6.2

- **Horloge de la caméra** : 24 MHz sur GPIO 36 par le routeur d'horloge
  du P4 (SPLL 480 MHz ÷ 20, `esp_cam_sensor_xclk`), plus par LEDC : les
  minuteries LEDC du P4 partagent une seule source d'horloge et celle du
  rétroéclairage la tient déjà (0.6.1 : « timer clock conflict »). Si
  l'horloge ne démarre pas, la recherche du capteur est tentée quand même.
- **PPA après une perte** : le transfert perdu reste compté en attente dans
  son client (0.6.1 : « exceed maximum pending transactions »). Le nouvel
  essai ouvre un nouveau client ; l'ancien est libéré s'il a fini entre-temps.
- **Emoji partout où s'affichent des noms** : polices de menus (champ de
  message, contacts, canaux, titres de conversation) en 24 px, polices
  mono (nom du nœud en haut à droite, détails) et menus compacts en 16 px.
  Troisième taille d'images : 16 px (≈ 172 Ko de flash en plus).
- **Carte** : les appuis sur ses boutons (recentrer, zoom, fiche) ne
  remontent plus jusqu'à elle comme un toucher sur le fond (qui la
  recentrait 0,4 s plus tard à l'endroit du bouton).

## Depuis la 0.6.3

- **Options : une seule page qui défile.** Plus de tuiles Écran / Système /
  Mise à jour : la page de travail passe en mode sans cartes
  (`meshcore_workspace_set_cardless`) et les trois familles se suivent,
  chacune dans son cadre avec son bandeau de titre. Le bandeau fixe en haut
  nomme la famille en cours de lecture (suivi du défilement) ;
  `meshcore_settings_show_family()` fait défiler jusqu'à elle.
- **Caméra sans PPA** : en 0.6.2, la rotation PPA de l'écran s'est bloquée
  pour de bon 0,7 s après que la caméra s'est mise à utiliser le PPA aussi.
  L'aperçu (225 px, miroir) et l'image du décodeur (gris 360 px, un pixel
  sur deux) sont maintenant faits par le processeur. Journal : premier
  cadre reçu, puis le nombre d'images et de décodages toutes les 5 s.
- **IPA sans balance des blancs ni correction de couleur** : le réglage
  SC202CS demande des coefficients de matrice > 4, hors des limites de
  l'ISP des P4 avant la révision 3 (`ISP_LL_CCM_MATRIX_INT_BITS` 2). Le
  scanner lit en gris : seules l'exposition, le débruitage et la netteté
  restent.
- **Ombres portées** seulement avec les animations (PC) : le moteur logiciel
  recalcule le flou à chaque image, et les grands panneaux en avaient de 30
  à 40 px.

## Depuis la 0.9.3

- **Correctif : la 0.9.2 ne démarrait pas.** Six secondes après le
  démarrage, juste après la réponse de l'ESP32-C6, la Tab5 s'arrêtait sur
  une vérification de FreeRTOS (`configASSERT` dans
  `vPortExitCriticalMultiCore`, appelée par le suivi de la mémoire par
  tâche d'ESP-IDF pendant un `realloc`) et l'écran clignotait en cyan.
  `CONFIG_HEAP_TASK_TRACKING` est retiré, avec la ligne « held by » qu'il
  permettait. À la place, sous 70 Ko de RAM interne libre, une ligne
  `internal RAM low: … KB free, DMA-capable … KB (largest block … KB)` au
  plus toutes les 30 s. Le reste de la 0.9.2 est inchangé.

## Depuis la 0.9.2

- **RAM interne rendue par la carte** : le journal 0.9.1 finissait à 54 Ko
  libres (17 Ko au plus bas) après avoir parcouru la carte, et plus aucune
  tuile ne se téléchargeait (« DMA RAM low »). Une connexion de
  téléchargement gardée ouverte est maintenant fermée après 20 s sans
  requête. Les fils de fond (tuiles, téléchargements, vérifications) ont
  leur pile en PSRAM : 24 Ko de RAM interne chacun rendus. Quand la RAM
  interne passe sous 90 Ko, le journal disait quelles tâches la tenaient
  (`CONFIG_HEAP_TASK_TRACKING`) : retiré en 0.9.3, il bloquait le
  démarrage.
- **L'écran avant le travail de fond** : la tâche LVGL tournait en
  priorité 1, sous les fils qui téléchargent et décodent les tuiles
  (priorité 5) ; elle passe à 3, ces fils à 2.
- **Carte plus fluide** : LVGL dessine l'écran en bandes de 36 lignes et
  appelait le dessin de la carte pour chacune ; les noms des nœuds étaient
  mesurés à chaque bande (la moitié du temps d'une image). Placement des
  marqueurs et des noms calculé une fois par vue, chaque bande ne dessine
  que ce qui la traverse ; plus de fond peint sous les tuiles. Une tuile
  qui arrive ne redessine que les cases encore en attente, plus toute la
  carte ; le changement d'un nœud sans effet sur la carte (batterie,
  signal) ne la redessine plus. Pendant un glissement : les marqueurs
  seuls, les noms au lâcher. Mesure sur ordinateur (`callgrind`, 30 nœuds
  nommés, 24 tuiles) : -39 % d'instructions par image en glissant. Le
  journal donne toutes les 10 s : passages de dessin, tuiles copiées,
  redessins complets et partiels.
- **Position approximative par Internet** (Options › Système › GPS,
  allumée par défaut) : sans GPS ni position fixe, la ville de l'adresse
  Internet (Geoapify IP Geolocation, avec la clé Geoapify, un crédit par
  demande, une fois par session) s'affiche en zone d'environ 5 km avec
  « ZONE APPROXIMATIVE • VILLE ». Jamais envoyée sur le réseau maillé,
  jamais utilisée pour le radar ni les distances, jamais écrite sur la
  microSD ; le journal ne donne ni la clé, ni l'adresse, ni les
  coordonnées.
- **GPS en recherche dit** : la ligne d'état de la carte dit « GPS EN
  RECHERCHE (N VISIBLES) » au lieu de « GPS 0 SAT. », qui faisait croire
  à un GPS perdu.

## Depuis la 0.9.1

- **Interface agrandie retirée** : le 125 % de la 0.9.0 agrandissait une
  image déjà dessinée (4 pixels devenaient 5) ; sur la Tab5, traits
  crénelés et polices moins nettes. Le réglage et l'agrandissement par le
  PPA sont retirés ; une ligne `ui_scale` restée dans `prefs.txt` est
  ignorée. Les ajustements de mise en page pour les écrans plus petits
  restent, avec leurs tests en 1024 × 576. Un agrandissement net demanderait
  de dessiner l'interface directement plus grande : reporté.
- **Témoins dans la barre d'état** : une cloche barrée à droite de l'heure
  quand Ne pas déranger est actif, un nuage barré quand Hors ligne l'est.
  Vérifiés chaque seconde ; la barre n'est redessinée que s'ils changent. En
  1280 × 720 et en 320 × 480.

## Depuis la 0.9.0

- **Son des notifications** : un carillon à deux notes pour un message, trois
  pour un nouveau contact, une pour une nouvelle version, par le haut-parleur
  de la Tab5 (codec ES8388 en I2C 0x10, I2S MCLK G30 / BCLK G27 / LRCK G29 /
  DOUT G26, amplificateur NS4150B par la broche P1 de l'extension 0x43,
  allumé seulement pendant le son). Sons générés en code
  (`meshcore_sound`), volume par l'atténuation numérique du codec. Muet en
  Ne pas déranger et dans la conversation ouverte. Options › Notifications ›
  Son (Sons, Volume, ESSAYER) ; le clic à chaque toucher reste à faire.
  Séquence du codec reprise d'esp_codec_dev (es8388.c, Apache-2.0).
- **Vérification automatique des mises à jour** : une minute après le
  démarrage puis une fois par jour (de nouveau après une heure quand GitHub
  n'a pas répondu), seulement avec Internet et Hors ligne coupé. Une version
  plus récente : un bandeau « Nouvelle version disponible », une seule fois
  par version ; le toucher ouvre Options › À propos.
- **Radar à positions réelles** (Accueil) : les 12 nœuds entendus le plus
  récemment, à leur vrai cap (nord en haut) et leur vraie distance depuis la
  position GPS ou fixe de la Tab5, sur une portée choisie pour trois quarts
  d'entre eux (500 m à 500 km) ; les plus lointains et ceux sans position au
  bord, leur étiquette le dit. Sans position de la Tab5, tous au bord avec une
  note.
- **Interface agrandie (125 %)**, retirée en 0.9.1 : Options › Écran › Affichage. LVGL dessine
  en 1024 × 576 et le PPA agrandit chaque zone pendant la rotation (zones
  alignées sur 4 pixels, pas de raccord) ; repli processeur sans le PPA ;
  toucher ramené à l'échelle. Appliqué au redémarrage. Les écrans ont été
  vérifiés à 1024 × 576 (tests de mise en page et d'interactions). 150 %
  (852 × 480) demande encore une passe de mise en page.

## Depuis la 0.8.4

- **24 Ko de RAM interne rendus** : une vérification terminée (test
  d'Internet chaque minute, RECHERCHER) gardait la pile de son fil (24 Ko de
  RAM interne) jusqu'à la vérification suivante ; le journal 0.8.3 montrait
  106 puis 82 Ko libres après RECHERCHER. Le fil est maintenant récupéré dès
  que son résultat est lu.

## Depuis la 0.8.3

- **RECHERCHER dit pourquoi il ne peut pas vérifier** : il répondait « Pas
  d'accès Internet » aussi quand le Wi-Fi marchait mais que le mode Hors
  ligne (réglages rapides des Options, « aucune requête Internet ») était
  actif. Il distingue maintenant : Hors ligne actif, Wi-Fi non connecté,
  Internet qui ne répond pas, vérification d'Internet en cours. Le journal
  série note chaque demande et la réponse de GitHub (code HTTP).
- **Mémoire interne** : la liste des nœuds déjà annoncés (0.8.2) prenait
  11 Ko de RAM interne en tampons fixes ; ils sont maintenant pris le temps
  de lire ou d'écrire le fichier, dans la PSRAM.

## Depuis la 0.8.2

- **Écran de veille** (modèle A « Horloge », choisi par Pierre) : à la mise en
  veille, l'heure en grands chiffres, la date, et trois pastilles (messages
  non lus, nœuds entendus depuis une heure, radio et fréquence), à 10 % de
  rétroéclairage ; puis l'écran s'éteint après « Puis écran éteint après »
  (1, 5, 10, 30, 60 min ou jamais ; 10 min par défaut). L'ensemble se décale
  de quelques pixels chaque minute. Sans écran de veille, l'écran s'éteint
  tout de suite comme avant. Le premier toucher réveille sans rien
  déclencher ; Vision nocturne reste par-dessus (`meshcore_screensaver`,
  prefs `screensaver`, `screen_off`).
- **Options** : quitter l'onglet le ramène à ses tuiles ; on revient sur la
  vue générale, plus sur la dernière page ouverte.
- **Nœuds que la radio ne garde pas** : la radio envoie
  PUSH_CODE_NEW_ADVERT aussi pour un nœud que son ajout automatique laisse de
  côté (un répéteur, réglage manuel) ; elle ne l'enregistre pas, et il
  revenait « nouveau » à chaque démarrage. Il est maintenant marqué NON
  AJOUTÉ, sa fiche l'indique et propose **AJOUTER AUX CONTACTS**
  (CMD_ADD_UPDATE_CONTACT avec la clé complète de son annonce) ; une fois
  ajouté, la radio le garde et le bouton redevient celui des favoris.
- **Alerte « Nouveau contact »** une seule fois par nœud, redémarrages
  compris : la liste des nœuds déjà annoncés (préfixes de clé seulement) est
  gardée dans `core5/config/seen_nodes.txt` (`meshcore_seen`, 256 au plus).
  Le journal série nomme les nœuds entendus que la radio ne garde pas.
- **Image du lecteur QR** : `qr_vue.bmp` n'est plus l'image prise à 8 s
  (la 0.8.0 avait saisi la table avant que le T-Deck soit visé) mais la
  meilleure depuis l'ouverture : une où un code a été repéré, sinon la plus
  contrastée ; une seconde fois si un code est repéré après coup.

## Depuis la 0.8.1

- **Vérifier la mise à jour** (Mise à jour et à propos) : RECHERCHER lit les
  « Releases » GitHub de Pierre747/Core5 (api.github.com, sans compte,
  60 vérifications par heure) et compare la plus récente publiée (brouillons
  exclus, bêtas si « Proposer aussi les versions bêta ») à la version
  installée : à jour, plus récente, nouvelle version (avec sa date), aucune
  publiée, dépôt introuvable ou privé, limite atteinte. Rien n'est téléchargé :
  la mise à jour se fait encore par USB (`meshcore_update`, testé).
- **Satellites** : la barre d'état de la carte finit par « GPS 7 SAT. »
  (« 7 SAT. » sur 320 px), 0 sans fix, tant que le GPS est activé ; la
  section GPS d'Options affiche toujours « Satellites connectés : N
  (M visibles) ».

## Depuis la 0.8.0 (refonte des Options, étape 2 : options MeshCore)

Chaque option passe par une commande officielle du protocole compagnon
MeshCore (Unit C6L, firmware 1.19) ou ne concerne que la Tab5.

- **Annonce automatique** (Profil et annonces) : désactivée, ou toutes les
  1, 3, 6, 12, 24 h, diffusée à tout le réseau (CMD_SEND_SELF_ADVERT, flood).
  La première deux minutes après le démarrage de la radio ; une annonce à la
  main repousse la suivante (`meshcore_mesh_auto`).
- **Position dans les annonces** : aucune, approximative (arrondie à 0,01°,
  environ 1 km, sur la Tab5 : le firmware compagnon ne connaît que « aucune »
  et « partager »), exacte. Source : le GPS ou la position fixe, jamais un
  point touché sur la carte. CMD_SET_ADVERT_LATLON puis advert_loc_policy de
  CMD_SET_OTHER_PARAMS (les autres champs relus de SELF_INFO). La radio écrit
  ses réglages en flash : une position qui bouge est renvoyée après 50 m, au
  plus toutes les 10 minutes. « Aucune » efface aussi les coordonnées gardées
  par la radio.
- **Identifiants de chemin** (Radio LoRa) : 1, 2 ou 3 octets
  (CMD_SET_PATH_HASH_MODE, lu dans DEVICE_INFO, protocole 10+).
- **Relevé radio** : bruit de fond, RSSI et SNR du dernier paquet, temps
  d'antenne (CMD_GET_STATS, STATS_TYPE_RADIO), relu toutes les 5 s tant que la
  page est ouverte.
- **Favoris** : le bit 0 des drapeaux d'un contact MeshCore. La fiche d'un
  nœud (appui long sur sa ligne dans Contacts) l'ajoute ou le retire :
  CMD_GET_CONTACT_BY_KEY, puis CMD_ADD_UPDATE_CONTACT avec la fiche telle que
  lue (chemin, position, dates), seul le drapeau changé. Un favori est épargné
  par le nettoyage des contacts inactifs (et par la radio pleine).
- **Alerte nouveau contact** (Notifications) : bandeau quand la radio entend
  un nœud pour la première fois (PUSH_CODE_NEW_ADVERT) ; le toucher ouvre le
  nœud. Rien en mode Ne pas déranger.
- **GPS** : satellites visibles (GSV, tous systèmes) à côté des satellites
  utilisés, et heure UTC du module dans Position et carte. La première heure
  GPS règle aussi l'horloge du C6L (sans Wi-Fi, elle n'en avait pas d'autre).
- **QR codes** : après 8 s sans lecture, une image de ce que voit le
  décodeur est écrite une fois par ouverture du scanner dans
  `core5/logs/qr_vue.bmp` (microSD, écrasée à chaque fois).

## Depuis la 0.7.1

- **Fuite de mémoire corrigée** (journal 0.7.0, présente depuis la 0.6.9) :
  la vérification d'Internet, un fil d'exécution par minute, gardait sa
  connexion HTTPS ouverte (keep-alive, propre au fil) et ne la fermait
  jamais : environ 6 Ko de mémoire interne, 30 Ko de PSRAM et un socket
  perdus par minute (133 Ko libres au démarrage, 74 Ko au bout de
  4 minutes). Le transport HTTP a maintenant `release()`, appelé par tout
  fil qui se termine (vérification d'Internet, ouvriers des tuiles).
- **QR codes** : un décodage sur deux porte sur le centre du cadre en
  pleine résolution (zoom × 2, même image de 360 px, même coût) : un code
  petit ou lointain y a deux fois plus de pixels par module. Le journal dit
  toutes les 5 s ce que le décodeur a vu : codes repérés mais pas lus
  (et pourquoi) et la lumière de l'image (sombre / moyenne / claire).

## Depuis la 0.7.0 (refonte des Options, étape 1 : les tuiles)

- **Options en tuiles** (maquette B, choisie le 11 décembre) : en haut, cinq
  réglages rapides (Wi-Fi, GPS, vision nocturne, ne pas déranger, hors
  ligne), d'un appui ; dessous, douze tuiles, chacune avec son état
  (fréquence et facteur de la radio, réseau Wi-Fi, fuseau, thème et
  rétroéclairage…). Une tuile ouvre sa page, « ‹ OPTIONS » revient. Plus
  d'en-tête décoratif ni de cartes de famille : toute la hauteur sert aux
  réglages. Sur 320 × 480 : trois colonnes, noms courts, icônes seules en
  haut.
- **Sections redistribuées** : Profil et annonces (nom, clé publique,
  annonce), Radio LoRa, Contacts (ajout automatique, nettoyage), Notifications,
  Position et carte (GPS d'abord), Wi-Fi, Date et heure, Stockage et
  sauvegardes (réinitialisation dans une « zone de danger »), Écran et
  verrouillage, Clavier et langue, Diagnostic (appareil, journaux), Mise à
  jour et à propos.
- **Ne pas déranger** (nouveau, `dnd=` dans prefs.txt) : plus de bannière
  à l'arrivée d'un message ; les messages restent non lus dans Messages.
- **Masqués** tant que la Tab5 n'a pas le pilote : Bluetooth, son, recherche
  de mise à jour par Internet (leur code et leurs tests restent).
- Chaque réglage visible s'appuie sur une commande officielle du protocole
  compagnon MeshCore (CMD_SET_ADVERT_NAME, CMD_SET_RADIO_PARAMS,
  CMD_SET_OTHER_PARAMS, CMD_SET_AUTOADD_CONFIG…) ou ne concerne que la Tab5.
  Les options MeshCore suivantes (annonce automatique, position dans les
  annonces, taille des identifiants de chemin, favoris, alerte nouveau
  contact, relevé radio, heure GPS) arrivent à l'étape 2.

## Depuis la 0.6.12

- **Statut d'un répéteur, mesures d'un capteur, connexion à une room** :
  jusqu'ici ces demandes n'étaient pas branchées vers la radio (refus
  immédiat, « pas de réponse du nœud »). Un répéteur ou un capteur MeshCore
  ne répond qu'aux clients de sa liste d'accès : CORE5 ouvre d'abord une
  session invité (CMD_SEND_LOGIN, mot de passe vide, accepté quand le mot de
  passe invité du nœud est vide, son réglage par défaut), puis envoie
  CMD_SEND_STATUS_REQ (RepeaterStats : batterie, bruit, paquets, temps
  d'antenne, durée de fonctionnement) ou CMD_SEND_TELEMETRY_REQ (Cayenne
  LPP : tension, température, humidité, pression). La session est gardée
  pour les demandes suivantes. Délai d'attente : l'estimation de la radio,
  entre 4 et 30 s, plus 3 s. La connexion à une room envoie le mot de passe
  saisi.
- **Raison précise d'un échec** dans la fiche du nœud : pas de réponse dans
  le délai, connexion invité refusée (mot de passe demandé), nœud absent des
  contacts de la radio, module radio absent.

## Depuis la 0.6.11

- **La carte ne s'arrête plus de charger** (journal 0.6.10) : la mémoire
  interne se stabilise d'elle-même vers 54 Ko libres (les petites
  allocations la remplissent jusqu'à la réserve, c'est voulu), et le seuil
  de 56 Ko de la 0.6.9 bloquait alors tout nouveau téléchargement, pour
  toujours (« tile download waits »). La réserve de mémoire interne gardée
  pour le DMA (lien SDIO du C6, microSD, AES, piles de tâches) passe de 32
  à 64 Ko (`CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL`), et le seuil d'une
  nouvelle connexion descend à 24 Ko libres (bloc de 10 Ko).
- **Avis toujours journalisés** (`meshcore_notice`) : « carte: réglages
  relus de la microSD » et « réglages enregistrés » apparaissent dans le
  journal de la Tab5 (les traces de la carte y sont coupées).

## Depuis la 0.6.10

- **Réglages de la carte gardés** (`core5/config/map.txt`, sans aucune
  clé) : fond choisi, cache, rayon, zooms, GPS, position fixe. Jusqu'à la
  0.6.9 ils restaient en mémoire vive : chaque redémarrage revenait sur
  Geoapify Dark Matter, et une clé CARTO semblait perdue (« clé API
  absente »). Relus dès que la microSD est connue, avant les écrans : le
  bon fournisseur et sa clé servent dès la première tuile. Écrits à chaque
  changement, seulement s'ils ont changé. Mêmes lignes que la partie
  `[map]` des sauvegardes (`meshcore_map_config_write`/`_set`).
- **Fond par défaut selon la clé** : tant qu'aucun fond n'a été choisi,
  les tuiles de la microSD d'abord, puis le fournisseur dont la clé est
  enregistrée (une clé CARTO seule donne CARTO Dark Matter).
- **Wi-Fi plus rapide sur un réseau connu** (journaux 0.5.3 à 0.6.8 :
  adresse IP entre 16 s et 2 min après le démarrage) :
  - le dernier réseau rejoint est demandé directement au démarrage et
    après une coupure, sans balayage préalable (3 s) ; balayage aussitôt
    s'il est introuvable ;
  - un réseau connu qui échoue (la première tentative après le démarrage
    du C6 échoue souvent, raisons 2 et 202) est redemandé 1,5 s plus tard,
    deux fois, toujours affiché « Connexion… », avant l'attente habituelle
    de 10 s et plus ; un mot de passe tapé et refusé reste dit tout de suite ;
  - le réseau rejoint passe en tête de la liste (rien n'est écrit s'il y
    est déjà, ni à chaque connexion) ;
  - le canal vu au balayage est donné au C6, qui commence par lui ;
  - le réveil du C6 (environ 2 s d'attente dans sa tâche) se fait pendant
    la construction des écrans (environ 4 s) au lieu d'après.

## Depuis la 0.6.9

- **Relais entendus pour un message de canal** (`src/app/meshcore_packet.c`,
  `test_meshcore_packet`) : la Tab5 recalcule le paquet MeshCore exact du
  message envoyé (AES-128 et HMAC-SHA256 du canal, vecteurs FIPS-197,
  RFC 4231 et trois messages chiffrés par la bibliothèque `cryptography`).
  Le Unit C6L transmet chaque paquet qu'il entend (`PUSH_LOG_RX_DATA`) ;
  quand un répéteur renvoie notre message, le paquet a le même contenu : la
  bulle affiche « diffusé ✓ • relayé N fois » et garde le chemin des trois
  premiers relais (pour le trace-route à venir). Rien entendu en 30 s :
  cadre rouge, « aucun relais entendu • appui long pour renvoyer ».
- **Appui long sur n'importe quel message** (DM, canal, reçu ou envoyé) :
  RENVOYER (DM non reçu, message de canal non relayé) et SUPPRIMER (deux
  touches en moins de 3 s : « Confirmer »). Supprimer n'efface que la Tab5.
- **Plus de pied de page** : sa place va aux pages, qui descendent jusqu'au
  bas de l'écran (8 px de marge), la carte jusqu'au bord. Le petit
  « MC / UI-LAB » du rail disparaît aussi.
- **Plus de curseur carré** au bout de la ligne « NETWORK / … » des pages.
- **Curseur de saisie bien visible** dans tous les champs (messages, canal,
  nom, Wi-Fi, clés de carte) : barre claire de 3 px, lettre sous le curseur
  sur fond violet, fixe (ne clignote plus).
- **Mémoire interne pendant les téléchargements de tuiles** (journal de la
  0.6.8 : mémoire interne épuisée vers 66 s, échecs microSD, SDIO du C6 et
  TLS, images jusqu'à 570 ms) : un seul téléchargement à la fois sur la
  Tab5, connexion HTTPS gardée ouverte vers le même serveur (une négociation
  TLS au lieu d'une par tuile), et aucune nouvelle connexion sous 56 Ko
  libres (ou un bloc de moins de 20 Ko) : la tuile attend. Le journal donne
  la mémoire interne toutes les 10 s (« memory: internal … »).

## Depuis la 0.6.8

- **Nœuds MeshCore sur la carte** (`src/ui/meshcore_map_nodes.c`) : la
  position annoncée par chaque nœud (contacts de la radio, nœuds entendus
  par une annonce ou une découverte), jamais estimée. Compagnon : disque
  cyan ; répéteur : losange ambre ; room : carré vert ; capteur : triangle
  rose ; inconnu : disque gris. Creux : entendu mais pas dans les contacts ;
  estompé : pas de nouvelles depuis un jour. Noms à côté, sans se
  chevaucher (pas de noms sous le zoom 9 quand plus de 12 nœuds).
- **Fiche d'un nœud** au toucher (la vue ne bouge pas) : type et nom,
  coordonnées (COPIER), entendu il y a…, distance depuis ta position, SNR,
  batterie, « pas dans tes contacts ». Elle se place au-dessus quand le nœud
  est en bas, suit le modèle et se ferme si le nœud disparaît.
- **Plus de textes de démonstration sur la Tab5** : le pied de page dit d'où
  viennent les données (« DONNÉES RÉELLES • UNIT C6L CONNECTÉ », « AUCUN
  MODULE RADIO CONNECTÉ »…) ; « SIMULATEUR PC • DONNÉES DE DÉMONSTRATION »
  seulement dans le simulateur. Les sous-titres des pages ne parlent plus de
  simulation. La Tab5 n'a jamais utilisé de données simulées : tout vient du
  Unit C6L.

## Depuis la 0.6.7

- **Clés API sur la microSD** : `core5/keys.bin`, scellé en AES-256-GCM
  comme `core5/wifi.bin` (`src/app/meshcore_keys_file.c`,
  `test_meshcore_keys_file`) ; relues à chaque démarrage. Sans carte :
  mémoire vive, comme avant.
- **Clé de scellement dérivée de la puce** (`firmware/main/tab5_secrets.c`) :
  SHA-256 d'un libellé, de l'identifiant unique 128 bits (eFuse
  `OPTIONAL_UNIQUE_ID`, lecture seule) et de l'adresse MAC d'usine. Elle
  survit à toute mise à jour, image complète comprise (qui efface la NVS).
  Une carte lue ailleurs ne montre rien ; la Tab5 et sa carte ensemble
  permettent toujours de lire, comme avant avec la clé en NVS non chiffrée.
  Un fichier scellé par la 0.6.6 (clé NVS) est ouvert une fois avec
  l'ancienne clé puis rescellé. Le libellé (« C5WF », « C5KY ») est
  authentifié : un fichier ne peut pas passer pour l'autre.
- **Options › Outils › Données de la microSD** : ce que la carte contient
  (clés, réseaux, lisibles ou non par cette Tab5) et RÉCUPÉRER, qui relit
  les deux fichiers sans redémarrer.
- **MODIFIER une clé** rouvre la clé enregistrée (masquée, l'œil l'affiche),
  curseur à la fin ; refermée sans changement, rien n'est demandé.
- **Majuscules verrouillées** : Maj deux fois en moins de 0,45 s ; la touche
  s'allume ; Maj à nouveau (ou quitter les lettres) les déverrouille.
- **Clé refusée** : le message dit ce que le fournisseur a répondu (CARTO
  répond comme sans clé à une clé inconnue).

## Depuis la 0.6.6

- **Clavier : page « #+= »**, ouverte depuis « ?123 » (touche en tête de la
  troisième rangée) : tous les signes ASCII qui manquaient (`_ [ ] { } < >
  | \ ^ ~ = + * % $ ' " ; ``), l'apostrophe ASCII comprise (les lettres
  gardent ’), puis ° § ± … • · “ ” –. « ?123 » gagne `_`. Tout caractère
  ASCII imprimable se tape, en AZERTY, QWERTY et QWERTZ
  (`test_meshcore_device_ui`).

## Depuis la 0.6.5

- **Clavier** : chaque appui et chaque relâchement redessinaient tout le
  clavier (1280 × 320, ~150 ms par image sur la Tab5 en 0.6.4). L'objet
  clavier n'a plus de style « pressé » ; la touche appuyée est colorée au
  moment de son dessin (`LV_EVENT_DRAW_DSC_BEGIN`) et seule elle est
  redessinée : environ 40 000 pixels à l'appui, 13 000 au relâchement
  (mesuré sur PC, bandes de 36 lignes). Test : `test_meshcore_device_ui`.
- **Tactile** : une tâche lit l'écran tactile toutes les 10 ms (au lieu
  d'une lecture par image, ~22 par seconde) et met appuis et relâchements
  dans une file (`src/app/meshcore_touch.c`) que LVGL vide en entier ; une
  frappe rapide n'est plus perdue entre deux images. Avec deux doigts, le
  dernier posé l'emporte, l'autre est ignoré jusqu'à ce qu'il se lève.
  Sans doigt, la ligne INT évite les lectures I2C. Test : `test_meshcore_touch`.
- **Caméra** : esp_video vide ses files de tampons au STREAMOFF ; ils sont
  remis en file avant chaque STREAMON (0.6.4 : viseur noir dès la deuxième
  ouverture). Toucher le bord de l'écran près de la caméra ne ferme plus
  le scanner (FERMER ou Échap).

## Depuis la 0.6.4

- **Radio LoRa : préréglages MeshCore.** MODIFIER ouvre la liste des 27
  préréglages de l'appli MeshCore (`src/app/meshcore_radio_presets.c`,
  API `api.meshcore.nz/api/v1/config`), celui en usage marqué ; la
  puissance reste réglable. Un réglage hors liste est nommé en tête.
- **Caméra** : couper la balance des blancs empêchait le pipeline de se
  créer (0.6.3 : « failed to detect IPA name=esp_ipa_awb »). Le réglage
  IPA est maintenant `firmware/camera/sc202cs_core5.json` : celui
  d'Espressif avec une matrice de couleur neutre, dans les limites (±4) de
  l'ISP des P4 v1.x, comme Espressif le fait pour le SC2336 sur ces puces.
- **Défilement** : bandes de 36 lignes (24 si la RAM interne manque) et le
  cadre de l'appli (barre du haut, pied) dessiné seulement dans les bandes
  qui le croisent : environ un quart de calcul en moins par image d'Options
  (mesuré sur PC avec callgrind, configuration LVGL de la Tab5).
- **Annonces visibles** : sur l'accueil, ANNONCER garde 1,8 s un balayage,
  des ondes et un contour qui gonfle, puis un éclair ; dans Contacts,
  ADVERTISE reste animé 1,8 s au moins (la radio envoie l'annonce en
  quelques millisecondes).
