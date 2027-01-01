<p align="center"><img src="docs/logo.svg" width="112" alt=""></p>
<h1 align="center">HEVC, HEIC, &amp; More LibreCodec</h1>
<p align="center">Apri più formati video, audio e immagini nelle app di Windows che usi già.</p>
<p align="center"><b><a href="#installazione">Installazione</a></b> &ensp;·&ensp;
  <b><a href="SHOWCASE.md">🖼️&nbsp;Showcase</a></b> &ensp;·&ensp;
  <a href="README.md">English</a></p>

> [!NOTE]
> **Novità della 0.16.0:** Esplora file mostra la prima pagina dei documenti anche senza Office, i circuiti
> stampati, i modelli 3D e i libri scansionati. Foto apre le immagini RAW di fotocamere e telefoni. Il lettore
> multimediale di Windows 11 riproduce AV2, MIDI e karaoke.
> [Tutte le novità](CHANGELOG.md) · [Aggiornamenti automatici](#aggiornamenti)

LibreCodec insegna a Windows 10 e 11 ad aprire HEVC e HEIC, AV1, MPEG-2, ProRes, DTS e molti altri formati. Non
è un lettore: aggiunge i decoder nei punti in cui i programmi per Windows li cercano. Così il lettore
multimediale di Windows 11, Foto, Esplora file, Firefox e gli altri programmi che si affidano a Windows funzionano e
basta.

**Ti serve davvero HEVC?** Durante il trasferimento l'iPhone può convertire una foto in JPEG. Un video MP4 può
usare H.264 anziché HEVC.
[Controlla il formato della foto o del video nel browser](https://tiadiff.github.io/librecodec/it/riconosci-formato/).
Il file resta sul dispositivo. Se Windows non lo apre, leggi come
[aprire le foto HEIC](https://tiadiff.github.io/librecodec/it/aprire-heic-windows-11/) o
[riprodurre i video HEVC](https://tiadiff.github.io/librecodec/it/hevc-windows-11/).

**Il video si vede ma non si sente?** Prima di installare un codec, controlla la traccia audio selezionata.
[Verifica AC-3 (Dolby Digital), E-AC-3 (Dolby Digital Plus) e DTS su Windows 11](https://tiadiff.github.io/librecodec/it/video-senza-audio-dts-dolby/).

Il lettore offre anche i sottotitoli che Windows non vede: quelli delle registrazioni TV (televideo, come la pagina 777
di Rai e Mediaset, e immagini DVB), di Blu-ray e DVD, il testo degli `.mp4` e il WebVTT; nei file che apre LibreCodec
anche SRT e ASS.

Oltre a HEIC e AVIF si aprono, con le miniature in Esplora file, le immagini JPEG XL, JPEG 2000, OpenEXR, Radiance HDR,
Targa, QOI, PCX, Netpbm, DPX, SGI, Sun raster, FITS, Photo CD, PICT, IFF e XPM, i disegni SVG e quelli di Windows e di
Office (`.wmf`, `.emf`), come le vecchie raccolte di clip art.

**Si aprono anche i file dei programmi di grafica che non hai**: i loghi e i disegni di Adobe Illustrator (`.ai`),
Photoshop (`.psd`, `.psb`), GIMP (`.xcf`), Krita (`.kra`) e OpenRaster (`.ora`), oltre alle texture dei videogiochi
(`.dds`). E così le **immagini mediche** dei CD di ospedali e dentisti (`.dcm`): radiografie, TAC, risonanze ed
ecografie, da guardare ma non per una diagnosi.

**In Esplora file si vede che cosa c'è dentro**, invece di un foglio bianco: la prima pagina dei PDF, i pezzi e le
macchine disegnati con qualunque CAD (`.step`, `.iges`), i disegni per il taglio laser e le frese (`.dxf`), i modelli 3D
da stampare o per lo schermo (`.stl`, `.3mf`, `.obj`, `.ply`, `.glb`, `.fbx`, `.3ds`, `.dae`, `.wrl`, `.vox`) con i loro
colori, le copertine dei libri (`.epub`, `.mobi`, `.azw3`, `.fb2`) e dei fumetti (`.cbz`, `.cbr`, `.cb7`).

**I documenti di Word, Excel e PowerPoint mostrano la prima pagina, anche se non hai Office** (`.docx`, `.xlsx`,
`.pptx`, e quelli vecchi: `.doc`, `.xls`, `.ppt`, `.rtf`), con caratteri, colori, immagini, tabelle e grafici. Con
Office, Esplora file mostrava solo i documenti in cui qualcuno aveva chiesto di salvare un'anteprima: ora si vedono
tutti. Quelli di LibreOffice e OpenOffice (`.odt`, `.ods`, `.odp`, `.odg`) sono nitidi a ogni grandezza. Lo stesso vale
per i disegni di Visio (`.vsdx`, `.vsd`), le stampe su file (`.xps`, `.oxps`), i documenti di WPS Office (`.wps`, `.et`,
`.dps`) e di Hancom Office (`.hwp`, `.hwpx`), e le tavole di Autodesk (`.dwf`, `.dwfx`).

**Le fatture elettroniche sembrano fatture** (`.xml`), con chi vende, chi compra, le voci, l'IVA e il totale, senza
caricarle su un sito: quelle italiane (*FatturaPA*) e quelle europee (UBL e CII, come Peppol, ZUGFeRD e Factur-X). **Dei
file firmati (`.p7m`) si vede il contenuto**: la prima pagina del contratto, dell'atto o della fattura, anche se hanno
firmato in più persone. Se la firma è valida, però, lo dice solo un programma di verifica.

**Le e-mail salvate come file** (`.eml`, e `.msg` di Outlook) mostrano mittente, data, testo, immagini e nomi degli
allegati. Le immagini che stanno su un sito non vengono mai scaricate: chi ha scritto non viene a sapere che qualcuno ha
guardato. I contatti (`.vcf`) diventano biglietti da visita, gli appuntamenti (`.ics`) il foglio di un calendario.

**Gli edifici si vedono come sono stati progettati** (`.ifc`), con muri, finestre, tetti, impianti e arredi nei loro
colori, senza Revit o ArchiCAD: è il formato aperto con cui studi, imprese e uffici si scambiano i progetti. I
**circuiti stampati** di KiCad (`.kicad_pcb`, `.kicad_sch`) e di EAGLE (`.brd`, `.sch`) e i file Gerber per chi li
produce sembrano già pronti, verdi e con le piazzole dorate.

**Schemi e appunti si leggono a colpo d'occhio**: i diagrammi di diagrams.net, l'ex draw.io (`.drawio`), gli schizzi di
Excalidraw (`.excalidraw`), i processi aziendali (`.bpmn`), i grafi di yEd (`.graphml`), le mappe mentali (`.xmind`,
`.mm`, `.mmap`), i testi in Markdown (`.md`) e i quaderni di Jupyter (`.ipynb`). I **libri scansionati** delle
biblioteche (`.djvu`) mostrano la prima pagina.

**Le cartine mostrano confini, strade e luoghi** (`.geojson`, `.topojson`, `.shp`), come quelle che regioni e comuni
pubblicano. Le **molecole** (`.mol`, `.sdf`, `.pdb`, `.cif`) sono formule come sui libri, oppure modelli con sfere,
nastri per le proteine e celle per i cristalli.

**Anche ciò che hai scansionato con il telefono si vede com'è**: gli oggetti e i mobili da mettere nella stanza con un
iPhone (`.usdz`), e le scansioni che sembrano una foto da ogni lato (`.splat`, `.spz`, `.ksplat`, `.sog` e molti
`.ply`). Le nuvole di punti di laser scanner e droni (`.las`, `.pcd`, `.pts`, `.xyz`) diventano colline e case.

**I ricami si vedono come finiti**, con i fili colorati e lucidi: sono i file per le macchine Brother (`.pes`), Tajima
(`.dst`), Janome (`.jef`, `.sew`), Husqvarna Viking e Pfaff (`.vp3`, `.hus`, `.vip`), Bernina e Melco (`.exp`), Singer
(`.xxx`) e per quelle industriali.

**Di quello che va a una macchina si vede il risultato**: la stampa 3D finita, anche se lo slicer non ha messo
l'anteprima nel file (`.gcode`, `.bgcode`), le stampe in resina (`.ctb`, `.photon`, `.pwmx`, `.goo`, `.sl1`), i percorsi
di frese, laser, torni e plotter (`.nc`, `.ngc`, `.tap`, `.plt`, `.hpgl`, `.rd`) e i progetti di LightBurn (`.lbrn2`),
xTool, VCarve, Silhouette e Brother. I **percorsi GPS** di orologi, telefoni e programmi di mappe (`.gpx`, `.kml`,
`.tcx`, `.fit`) sono disegnati come su una cartina. Ci sono anche i personaggi in pixel di Aseprite e i caratteri per i
siti (`.woff`, `.woff2`).

**Le app per telefoni mostrano la loro icona** (`.apk`, `.xapk`, `.ipa`), e così i programmi del Microsoft Store
(`.msix`, `.appx`), le estensioni dei browser (`.crx`, `.xpi`), i programmi del Mac (`.icns`), i giochi per Nintendo DS
(`.nds`) e tutto ciò che si aggiunge a Minecraft: mod, pacchetti e mondi (`.jar`, `.mcpack`, `.mcaddon`, `.mcworld`).
**Le costruzioni di Minecraft si vedono in 3D**, blocco per blocco (`.litematic`, `.schem`, `.schematic`), e così i
modelli di Blockbench (`.bbmodel`). Dei pacchetti di Unity (`.unitypackage`) e degli elementi di Unreal Engine
(`.uasset`) si vede che cosa contengono. **I giochi fatti dai bambini con Scratch** (`.sb3`, `.sb2`) mostrano la scena
con cui iniziano, e i fogli di GeoGebra (`.ggb`) la loro figura.

**Lo stesso vale per i file dei programmi che non hai**: disegni di AutoCAD (`.dwg`), modelli di SolidWorks, Inventor,
CATIA, NX, Creo, Solid Edge, Fusion, Rhino, SketchUp, 3ds Max, Blender e FreeCAD, CorelDRAW (`.cdr`), InDesign
(`.indd`), `.eps`, Affinity, Sketch e Procreate, i documenti del Mac (`.pages`, `.numbers`, `.key`) e di Publisher. È
l'immagine che il programma ha messo nel file quando l'ha salvato: per vederlo tutto serve il programma.

**Si aprono anche le foto RAW**: quelle di Canon, Nikon, Sony, Fujifilm, Panasonic, Olympus, Pentax, Samsung, Leica,
Sigma e GoPro (`.cr2`, `.cr3`, `.nef`, `.arw`, `.raf`, `.rw2`, `.orf`, `.pef`, `.gpr`, …), per cui Windows 11 rimanda a
un'estensione dello Store, e i `.dng` che rifiuta, come i ProRAW degli iPhone più recenti. Si vede la foto finita che la
fotocamera ha messo nel file. **Se è piccola, come nelle Panasonic e in molte Sony, o
manca, LibreCodec sviluppa la foto dai dati del sensore**, con tutti i pixel e con l'aspetto che le avrebbe dato la
fotocamera.

Si aprono anche le registrazioni interrotte a metà (OBS Studio, browser, videocamere), i filmati di telecamere di
sorveglianza, GoPro e vecchi videogiochi, i messaggi dei dittafoni, i file MIDI e le basi per il karaoke (`.mid`,
`.kar`, `.rmi`), la musica dei *tracker* (`.mod`, `.xm`, `.s3m`, `.it`) e quella delle console (`.nsf`, `.spc`, `.vgm`,
`.gbs`): in tutto [oltre 280 tipi di file](src/setup/containers.cpp), più quelli che Windows apre già da sé.

C'è anche l'AV2, il successore dell'AV1 uscito quest'anno: i primi programmi che lo producono sono appena arrivati.

I MIDI li suona il lettore multimediale di Windows 11, che da solo non li apre, con gli strumenti che ogni Windows ha
già. **Se contengono le parole diventano un vero karaoke**: a tutto schermo, in caratteri grandi, con le sillabe che si
colorano mentre si cantano, i versi successivi sotto e il conto alla rovescia prima di ogni strofa.

L'elenco dei formati, i dettagli e le prestazioni misurate sono nel [README in inglese](README.md). LibreCodec è stato
provato anche con 3912 filmati e suoni della raccolta di FFmpeg, più di metà dei quali mandati agli sviluppatori dagli
utenti, spesso per un problema: il motore del lettore multimediale di Windows 11 da solo ne riproduce 985, con
LibreCodec 3875. Di 466 foto HEIC e AVIF da telefoni, fotocamere e raccolte di collaudo restano chiuse solo le sette
rovinate apposta. Di 1013 immagini negli altri formati, prese da raccolte simili e dal web, se ne aprono 988, e di 272
foto RAW da circa 190 fotocamere e telefoni 259.

## Installazione

Il modo più rapido è un solo comando in PowerShell:

```powershell
irm https://raw.githubusercontent.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/main/install.ps1 | iex
```

[install.ps1](install.ps1) scarica l'ultima versione da GitHub, ne controlla l'impronta SHA-256 e la installa per tutti
gli utenti come `install.cmd`, perciò Windows chiede il permesso. Poi riavvia i programmi che devono usare i nuovi
formati.

Oppure a mano:

1. Scarica `HEVC-HEIC-and-More-LibreCodec-….zip` dall'[ultima versione](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/releases/latest).
2. Estrai l'archivio e avvia `install.cmd` nella nuova cartella.
3. Riavvia i programmi che devono usare i nuovi formati.

LibreCodec [non è ancora firmato](docs/code-signing.md), perciò Windows chiede se vuoi davvero avviarlo: scegli
*Esegui*, oppure *Ulteriori informazioni* e poi *Esegui comunque*. Non lo chiede se prima di estrarre l'archivio spunti
*Annulla blocco* nelle sue proprietà. Il *Controllo intelligente delle app*, dove è attivo, blocca i programmi non
firmati senza chiedere. Gli archivi li compila GitHub dal codice sorgente della loro versione, e GitHub
[lo certifica](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/attestations). Per controllare un
archivio che hai scaricato:

```powershell
gh attestation verify <archivio> --repo tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS
```

Le versioni fino alla 0.14.0-alpha.1 sono state compilate prima che la repository prendesse il nome attuale: per
quelle scrivi `--repo tiadiff/librecodecs`. Le versioni più recenti elencano anche l'impronta SHA-256 di ogni file in
`SHA256SUMS.txt`; `Get-FileHash <archivio>` in PowerShell la calcola per il file che hai.

Prima di ogni pubblicazione Microsoft Defender controlla l'archivio e l'installazione. Un antivirus può però diffidare
lo stesso di un programma nuovo e senza firma, cioè tirare a indovinare. In quel caso non disattivarlo: controlla la
provenienza del file con il comando qui sopra, poi
[scrivici](https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/issues) come lo chiama (in *Sicurezza di
Windows > Protezione da virus e minacce > Cronologia protezione*) e di quale versione si tratta.

Servono Windows 11 a 64 bit, oppure Windows 10 dalla versione 1809, e un processore Intel o AMD. I test girano su
Windows 11 e su Windows Server 2022 e 2025: chi lo prova su Windows 10 ci faccia sapere com'è andata.

Per disinstallarlo, cerca **HEVC, HEIC, & More LibreCodec** in *Impostazioni > App*.

### Aggiornamenti

**LibreCodec si aggiorna da solo.** Una volta al giorno Windows cerca su GitHub una nuova versione stabile, ne controlla
l'impronta SHA-256 e la installa, senza finestre né domande. Le versioni di prova sono escluse, e con una connessione a
consumo non scarica nulla. I programmi aperti si accorgono della nuova versione quando li riavvii. `lcctl status` dice
quando è stato fatto l'ultimo controllo.

Nella cartella `C:\Program Files\LibreCodecs`, `lcctl update` installa subito la nuova versione e
`lcctl update --automatic off` spegne gli aggiornamenti automatici, anche per le versioni successive. Come funzionano e
di che cosa bisogna fidarsi è spiegato [in inglese](docs/architecture.md#updates).

Le versioni fino alla 0.14.0, e quelle che si chiamavano **LibreCodecs**, non lo fanno ancora: installaci sopra una
volta la nuova, in uno dei modi descritti qui. La cartella resta la stessa.

### Con un gestore di pacchetti

Con [Scoop](https://scoop.sh):

```powershell
scoop bucket add librecodec https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS
scoop install librecodec/librecodec
```

Come `install.cmd`, Scoop installa LibreCodec per tutti gli utenti, perciò Windows chiede il permesso. Si aggiorna da
solo come ogni installazione, ma anche `scoop update librecodec` porta le nuove versioni; `scoop uninstall librecodec`
lo rimuove.

### Compilarlo da sé

Servono Git e [Visual Studio](https://visualstudio.microsoft.com) 2022 o successivo con *Sviluppo di applicazioni
desktop con C++*. In PowerShell, in una cartella senza spazi nel percorso:

```powershell
git clone https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS librecodecs
cd librecodecs
.\build.ps1
.\dist\lcctl.exe install --all-users
```

Senza `--all-users` non serve un amministratore, ma allora non funziona nulla nei programmi avviati come
amministratore e nelle app dello Store, compreso il lettore multimediale di Windows 11, e LibreCodec non si fa carico
dei file che Windows apre senza riuscire a riprodurli.

## Buono a sapersi

**Il doppio clic** apre nel lettore multimediale di Windows 11 i file che solo LibreCodec conosce, se nessun altro
programma se ne occupa. Dove ce n'è più d'uno, Windows chiede quale usare: si cambia idea con *Apri con > Scegli un'altra
app*.

**Esplora file** mostra quanto durano, quanto sono grandi le immagini, e della musica titolo, artista, album e
copertina. Li trova anche nelle ricerche per *tipologia:musica* e *tipologia:video*. Dei file `.mkv` e `.webm` mostra solo
durata e titolo: li legge Windows, che non accetta nessun altro.

**I sottotitoli** restano spenti finché qualcuno non li sceglie. Nel lettore multimediale di Windows 11 il pulsante
*Lingue e sottotitoli* è sotto il filmato. Quelli del televideo hanno il nome della lingua e la pagina, per esempio
*Italiano (777)*; *CC* indica quelli per non udenti.

**I filmati HEVC delle videocamere**, con colori 4:2:2, li decodifica la scheda grafica. Se quella che mostra il filmato
non ne è capace, come succede spesso con NVIDIA e AMD, i filmati in 4K li decodifica quella integrata nei processori
Intel. `lcctl status` elenca ciò che ogni scheda sa fare.

**Se il computer è troppo lento** per un filmato, LibreCodec salta qualche immagine invece di lasciarlo fermo. Quanto è
veloce la versione 0.14.0 rispetto alla 0.13.0 lo mostrano queste figure: [riproduzione](docs/images/0.14.0-playback.it.png)
e [velocità dei decoder](docs/images/0.14.0-speed.it.png). Come sono state fatte le prove è spiegato
[in inglese](docs/performance.md).

Con `lcctl probe <file> --details` vedi il tempo di lavoro della CPU per fotogramma, sommato su tutti i thread,
e su quali schede Windows ha misurato attività di decodifica video nel processo. Una scheda può ricevere le
immagini decodificate da un’altra o dalla CPU. Se i contatori non sono disponibili o il filmato è molto breve,
l’assenza di una misura non dimostra che abbia lavorato solo la CPU. Aggiungi `--cpu` per confrontare i risultati.

Con `--p010` chiedi immagini a 10 bit invece di provare prima a 8 bit. Se il lettore non accetta P010,
la prova lo segnala senza passare a un altro formato. Vale solo per questa prova, non modifica gli altri
programmi o il file e non aggiunge dettaglio a un filmato a 8 bit.

**Le foto HEIC e AVIF** vengono aperte dalle *Estensioni per immagini HEIF* di Microsoft, se sono installate, con i
decoder di LibreCodec al posto di quelli a pagamento dello Store. Quelle estensioni ignorano la trasparenza: se ti
serve, disinstallale da *Impostazioni > App* e le immagini le aprirà LibreCodec da solo.

**Foto RAW.** LibreCodec mostra la foto che la fotocamera ha salvato nel file. Se è piccola o manca, può sviluppare
i dati del sensore in circa un secondo. I colori possono differire, soprattutto con i DNG. Il decoder segnala ai
programmi che l'immagine è già orientata.

Foto ed Esplora file non usano sempre lo stesso decoder. Se è installata l'*Estensione per immagini RAW* di Microsoft,
può continuare a occuparsi del file. Alcune foto Canon CRW e Nikon NEF si aprono allora in Foto ma rimangono senza
miniatura in Esplora file. Anche l'orientamento può variare tra versioni diverse di Foto.

**Le immagini JPEG XL** si aprono in Foto. Gli altri nuovi tipi, come `.psd`, `.ai`, `.xcf` e `.dcm`, l'app non li
accetta: se nessun programma se ne occupa, il doppio clic li apre nel *Visualizzatore foto di Windows*, che in Windows
c'è sempre stato. Possono aprirli anche gli altri programmi che usano il componente di Windows per le immagini.

**I browser** decodificano da soli quasi tutti i filmati, ma non l'HEVC:

| | HEVC nelle pagine web |
|---|---|
| Firefox | con LibreCodec, se la scheda grafica lo sa decodificare. Allora le affida anche l'AV1, che altrimenti pesa sul processore |
| Chrome, Opera | sempre, se la scheda grafica lo sa decodificare: non chiedono nulla a Windows |
| Edge | solo con le *Estensioni video HEVC* dello Store: trova LibreCodec, ma non accetta altro |

**Gli altri utenti del computer** possono usare subito i decoder nei programmi desktop, e tutto il resto, come le app dello
Store e le immagini HEIC, dopo un nuovo accesso: Windows lo gestisce separatamente per ogni utente.

## Cosa non funziona

- Su Windows 10 con Web Media Extensions 1.0.20875.0, l'Opus 5.1 in Ogg (`.opus`, `.ogg`) può non partire anche se
  lo stereo funziona. Si può [copiare la traccia in Matroska](docs/troubleshooting.md#opus-surround-in-ogg) (`.mka`)
  senza ricodificarla. Cambiare nome al file non basta.
- I video che un lettore apre dal web restano a Windows, anche quando non riesce a riprodurli. Succede con l'H.264 a 10 bit o
  4:2:2, l'AAC con più di sei canali e l'MPEG-2 4:2:2 se è installata l'estensione MPEG-2 di Microsoft.
- Il televideo in arabo e in ebraico non viene mostrato. I sottotitoli dei DVD hanno un numero al posto del nome e
  colori ricostruiti, perché entrambi stanno in un altro file. Prima della versione 2004 di Windows 10 i file aperti da
  LibreCodec non hanno sottotitoli.
- Dolby Vision viene mostrato come HDR10 o HLG: le indicazioni per adattare ogni scena a uno schermo meno luminoso non
  vengono usate. Se è installata l'estensione HEVC dello Store, viene interpellata per prima, e senza quella per Dolby
  Vision i filmati in profilo 5 appaiono viola e verdi.
- L'AV2 è appena nato. Nessuna scheda grafica lo decodifica ancora, e il decoder per il processore sta diventando più
  veloce di mese in mese. Il Full HD a 10 bit con più di 30 immagini al secondo è troppo per quasi tutti i computer.
- Le immagini alla fine hanno 8 bit per colore: OpenEXR, Radiance HDR e quelle ad alta gamma dinamica vengono adattate a
  uno schermo normale. Non si aprono gli OpenEXR con più valori di profondità per pixel o con i colori a risoluzione
  ridotta, né i file di Photoshop in modalità *Multicanale*.
- I documenti di Office sono disegnati solo per la miniatura. Una riga può andare a capo una parola prima o dopo che in
  Word, le scritte ad arco sono diritte, e i documenti con una password o precedenti al 1997 non ne hanno.
- Le miniature di modelli, scansioni, ricami e istruzioni per le macchine sono disegnate apposta: nessun programma apre
  questi file. Mancano le immagini che un modello tiene in file separati, e ciò che una macchina calcola da sé con le
  variabili. Una stanza scansionata si vede da fuori. I `.laz`, cioè i `.las` compressi, non si aprono.
- Le foto RAW non si possono regolare: si vedono come le voleva la fotocamera, e ciò che è troppo scuro o troppo chiaro
  non si recupera. Se corregge l'obiettivo in un modo tutto suo, i bordi possono essere un po' diversi. Le prime due
  fotocamere di Sigma non sono riconosciute.
- I disegni `.svg` si vedono senza filtri, animazioni e script. Quelli di Adobe Illustrator devono essere salvati con
  l'opzione *Crea file PDF compatibile*, che di solito è attiva, e con la versione 9 o una successiva. Gli `.eps` non si
  aprono, ma molti hanno la miniatura.
- Se in un file ci sono più immagini, come le sezioni di una TAC o le pagine di un disegno, se ne vede una sola. Le
  immagini mediche non sono abbastanza precise per una diagnosi. Nei file di GIMP mancano i filtri che la versione 3
  applica ai livelli.
- I MIDI usano gli strumenti di Windows: niente altri banchi di suoni, come gli `.sf2`, né le regolazioni che conosce solo
  il sintetizzatore di una marca.
- I contenuti protetti, come i Blu-ray e lo streaming, non si possono decodificare.
- LibreCodec legge e basta: non salva e non converte.

## Guide tecniche

[Architettura](docs/README.md), [lettura e uscita video](src/README.md), [strumenti e distribuzione](tools/README.md) e
[test](tests/README.md), con i [campioni](tests/media/README.md) che usano.

## Licenza

[MIT](LICENSE). Contiene FFmpeg, Game Music Emu, mpg123 e LibRaw (LGPL 2.1) e altro software elencato in
[THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt). In alcuni Paesi certi formati, soprattutto HEVC e VVC, sono
coperti da brevetti. LibreCodec non comprende licenze su questi brevetti, né con il codice sorgente né con i programmi
già compilati: chi li ridistribuisce o li usa in un prodotto deve verificare se gli serve una licenza.
