# LibreCodec · campioni sintetici e riferimenti

[← LibreCodec · suite di regressione multimediale](../README.md)

Matrice dei confronti video con ingresso, riferimento, risoluzione, numero di immagini, percorso di lettura e criterio di precisione. Audio e immagini ferme hanno procedure distinte.

*In English: the comments in [generate.ps1](generate.ps1)*

**In questa pagina**  
[Cosa misura una fixture](#sezione-01) · [Inventario delle coppie di verifica](#sezione-02) · [Come interpretare una divergenza](#sezione-03) · [Rigenerazione mirata e dipendenze](#sezione-04)

[Video](../decode_test.cpp)  ·  [Audio](../audio_test.cpp)  ·  [Immagini](../image_test.cpp)  ·  [Lettura dei dati](../support/media.cpp)

<a id="sezione-01"></a>

## Cosa misura una fixture

Qui convivono media sintetici, programmi che li producono e riferimenti per il confronto dei fotogrammi decodificati. Non sono tre copie equivalenti del contenuto. Per riprodurre una regressione conservare sia i parametri di generazione sia il flusso originale e il riferimento effettivamente usato dal test. Il nome del codec non basta: contenitore, profilo e formato d’uscita cambiano il tratto di codice attraversato.

Il vettore `kVideoCases` di [decode_test](../decode_test.cpp) contiene **71 ingressi**, di cui 41 richiedono la sorgente interna. Per 50 è indicato `isExact`. Sono presenti 84 riferimenti con il relativo input. La differenza riguarda campioni esterni a questo vettore: non indica file mancanti né casi falliti.

| Uscita MF | Formato prodotto dal generatore | Significato | Casi |
| --- | --- | --- | --- |
| NV12 | nv12 | 4:2:0 a 8 bit, luminanza e UV intercalate | 40 |
| P010 | p010le | 4:2:0 a 10 bit in parole a 16 bit | 4 |
| YUY2 | yuyv422 | 4:2:2 a 8 bit impacchettato | 8 |
| Y210 | y210le | 4:2:2 a 10 bit impacchettato | 8 |
| RGB32 | bgr0 | RGB a 8 bit per componente, un byte non usato | 11 |

### Miniature di Esplora file

I 29 file in [previews](previews) sono campioni sintetici locali, non documenti degli utenti. I disegni, la struttura dell’edificio e gli schemi riprendono le forme minime delle prove della libreria. Carta, calendario, messaggio, foglio di calcolo, quaderno con grafici e fattura sono esempi fittizi; la busta della fattura usa un certificato di prova e non serve a verificare la validità di una firma. Il quaderno contiene risultati già disegnati: non eseguire codice per leggerlo. La pagina DjVu è un disegno di prova con testo e onde.

[La verifica](../preview_matrix.cpp) richiede 28 immagini non vuote e il rifiuto di un XML che non è una fattura. Confronta le rappresentazioni della stessa fattura, molecola e costruzione, distingue i due significati di GBR e conta i pixel neri della pagina DjVu anche nella sola metà superiore. Conservare i byte dei campioni, compresi i fine riga della posta. Se si cambia la pagina, aggiornare i riferimenti solo dopo averne controllato l’orientamento.

<a id="sezione-02"></a>

## Inventario delle coppie di verifica

Gli estremi in pixel e le righe video provengono dai riferimenti salvati, non da una nuova decodifica. **Interna** significa che il test richiede la sorgente di questo progetto. **Percorso ordinario** non impone un particolare decoder. La colonna `isExact` è la scelta del codice per il caso, non il risultato del confronto né una misura di fedeltà visiva.

<details>
<summary>Apri le 84 coppie input–riferimento</summary>

| Ingresso | Dati attesi | Pixel | Frame di riferimento | Uscita | Sorgente nel test | isExact |
| --- | --- | --- | --- | --- | --- | --- |
| [asv2.avi](asv2.avi) | [riferimento](asv2.avi.framemd5) | 320 × 176 | 4 | NV12 | Interna | No |
| [av1-main.ivf](av1-main.ivf) | [riferimento](av1-main.ivf.framemd5) | 320 × 180 | 30 | NV12 | Interna | Sì |
| [av1-main.mkv](av1-main.mkv) | [riferimento](av1-main.mkv.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [av1-main.mp4](av1-main.mp4) | [riferimento](av1-main.mp4.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [av1-main10.mp4](av1-main10.mp4) | [riferimento](av1-main10.mp4.framemd5) | 320 × 180 | 30 | P010 | Percorso ordinario | Sì |
| [av1-small.mp4](av1-small.mp4) | [riferimento](av1-small.mp4.framemd5) | 256 × 144 | 6 | — | Fuori da kVideoCases | — |
| [av2-cropped.ivf](av2-cropped.ivf) | [riferimento](av2-cropped.ivf.framemd5) | 304 × 168 | 30 | NV12 | Interna | Sì |
| [av2-main.ivf](av2-main.ivf) | [riferimento](av2-main.ivf.framemd5) | 320 × 180 | 30 | NV12 | Interna | Sì |
| [av2-main10.mp4](av2-main10.mp4) | [riferimento](av2-main10.mp4.framemd5) | 320 × 180 | 30 | P010 | Interna | Sì |
| [av2-stereo.obu](av2-stereo.obu) | [riferimento](av2-stereo.obu.framemd5) | 320 × 180 | 30 | NV12 | Interna | Sì |
| [cinepak.avi](cinepak.avi) | [riferimento](cinepak.avi.framemd5) | 320 × 180 | 6 | RGB32 | Percorso ordinario | Sì |
| [dirac.mkv](dirac.mkv) | [riferimento](dirac.mkv.framemd5) | 320 × 180 | 3 | YUY2 | Interna | Sì |
| [dnxhr-hq.mov](dnxhr-hq.mov) | [riferimento](dnxhr-hq.mov.framemd5) | 320 × 180 | 6 | — | Fuori da kVideoCases | — |
| [dnxhr-hq.mxf](dnxhr-hq.mxf) | [riferimento](dnxhr-hq.mxf.framemd5) | 320 × 180 | 6 | YUY2 | Interna | No |
| [ffv1.mkv](ffv1.mkv) | [riferimento](ffv1.mkv.framemd5) | 320 × 180 | 6 | NV12 | Interna | Sì |
| [flashsv.flv](flashsv.flv) | [riferimento](flashsv.flv.framemd5) | 320 × 180 | 4 | RGB32 | Interna | Sì |
| [gif.mov](gif.mov) | [riferimento](gif.mov.framemd5) | 320 × 180 | 2 | RGB32 | Interna | Sì |
| [h263-plus.avi](h263-plus.avi) | [riferimento](h263-plus.avi.framemd5) | 320 × 180 | 10 | NV12 | Percorso ordinario | No |
| [h264-422-10.avi](h264-422-10.avi) | [riferimento](h264-422-10.avi.framemd5) | 320 × 180 | 6 | Y210 | Interna | Sì |
| [h264-422-10.mp4](h264-422-10.mp4) | [riferimento](h264-422-10.mp4.framemd5) | 320 × 180 | 6 | Y210 | Interna | Sì |
| [h264-422-10.mxf](h264-422-10.mxf) | [riferimento](h264-422-10.mxf.framemd5) | 320 × 180 | 6 | Y210 | Interna | Sì |
| [h264-422-10.ts](h264-422-10.ts) | [riferimento](h264-422-10.ts.framemd5) | 320 × 180 | 4 | — | Fuori da kVideoCases | — |
| [h264-no-b.avi](h264-no-b.avi) | [riferimento](h264-no-b.avi.framemd5) | 320 × 180 | 4 | — | Fuori da kVideoCases | — |
| [h264.avi](h264.avi) | [riferimento](h264.avi.framemd5) | 320 × 180 | 15 | NV12 | Interna | Sì |
| [h264.flv](h264.flv) | [riferimento](h264.flv.framemd5) | 320 × 180 | 30 | — | Fuori da kVideoCases | — |
| [h264.mpg](h264.mpg) | [riferimento](h264.mpg.framemd5) | 320 × 180 | 15 | NV12 | Interna | Sì |
| [hevc-422-10-large.mp4](hevc-422-10-large.mp4) | [riferimento](hevc-422-10-large.mp4.framemd5) | 2560 × 1440 | 12 | Y210 | Percorso ordinario | Sì |
| [hevc-422-10.mp4](hevc-422-10.mp4) | [riferimento](hevc-422-10.mp4.framemd5) | 320 × 180 | 30 | Y210 | Percorso ordinario | Sì |
| [hevc-422.mp4](hevc-422.mp4) | [riferimento](hevc-422.mp4.framemd5) | 320 × 180 | 8 | YUY2 | Percorso ordinario | Sì |
| [hevc-cropped.hevc](hevc-cropped.hevc) | [riferimento](hevc-cropped.hevc.framemd5) | 176 × 104 | 10 | NV12 | Interna | Sì |
| [hevc-layers.mp4](hevc-layers.mp4) | [riferimento](hevc-layers.mp4.framemd5) | 320 × 180 | 30 | — | Fuori da kVideoCases | — |
| [hevc-main.hevc](hevc-main.hevc) | [riferimento](hevc-main.hevc.framemd5) | 320 × 180 | 30 | NV12 | Interna | Sì |
| [hevc-main.mkv](hevc-main.mkv) | [riferimento](hevc-main.mkv.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [hevc-main.mp4](hevc-main.mp4) | [riferimento](hevc-main.mp4.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [hevc-main.ts](hevc-main.ts) | [riferimento](hevc-main.ts.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [hevc-main10-hdr.mp4](hevc-main10-hdr.mp4) | [riferimento](hevc-main10-hdr.mp4.framemd5) | 320 × 180 | 30 | P010 | Percorso ordinario | Sì |
| [hevc-nine-references.mp4](hevc-nine-references.mp4) | [riferimento](hevc-nine-references.mp4.framemd5) | 320 × 180 | 30 | — | Fuori da kVideoCases | — |
| [hevc-rotated.mp4](hevc-rotated.mp4) | [riferimento](hevc-rotated.mp4.framemd5) | 180 × 320 | 30 | — | Fuori da kVideoCases | — |
| [hevc-small.hevc](hevc-small.hevc) | [riferimento](hevc-small.hevc.framemd5) | 192 × 108 | 10 | — | Fuori da kVideoCases | — |
| [hevc-untimed.hevc](hevc-untimed.hevc) | [riferimento](hevc-untimed.hevc.framemd5) | 64 × 64 | 125 | — | Fuori da kVideoCases | — |
| [huffyuv.avi](huffyuv.avi) | [riferimento](huffyuv.avi.framemd5) | 320 × 180 | 4 | YUY2 | Interna | Sì |
| [jpeg2000-10.mov](jpeg2000-10.mov) | [riferimento](jpeg2000-10.mov.framemd5) | 320 × 180 | 4 | Y210 | Percorso ordinario | Sì |
| [jpeg2000.mov](jpeg2000.mov) | [riferimento](jpeg2000.mov.framemd5) | 320 × 180 | 4 | YUY2 | Percorso ordinario | Sì |
| [jpegls.avi](jpegls.avi) | [riferimento](jpegls.avi.framemd5) | 320 × 180 | 2 | RGB32 | Interna | Sì |
| [movie-amv.amv](movie-amv.amv) | [riferimento](movie-amv.amv.framemd5) | 160 × 120 | 30 | NV12 | Interna | No |
| [movie-av1-opus.webm](movie-av1-opus.webm) | [riferimento](movie-av1-opus.webm.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [movie-flv.flv](movie-flv.flv) | [riferimento](movie-flv.flv.framemd5) | 320 × 180 | 30 | NV12 | Interna | No |
| [movie-hevc-eac3.mkv](movie-hevc-eac3.mkv) | [riferimento](movie-hevc-eac3.mkv.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [movie-mpeg1-mp2.mpg](movie-mpeg1-mp2.mpg) | [riferimento](movie-mpeg1-mp2.mpg.framemd5) | 128 × 96 | 6 | NV12 | Interna | No |
| [movie-mpeg2-ac3.ts](movie-mpeg2-ac3.ts) | [riferimento](movie-mpeg2-ac3.ts.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | No |
| [movie.rm](movie.rm) | [riferimento](movie.rm.framemd5) | 160 × 96 | 30 | NV12 | Interna | No |
| [movie.swf](movie.swf) | [riferimento](movie.swf.framemd5) | 160 × 90 | 30 | NV12 | Interna | No |
| [movie.wtv](movie.wtv) | [riferimento](movie.wtv.framemd5) | 128 × 96 | 30 | NV12 | Interna | No |
| [mpeg1.mpg](mpeg1.mpg) | [riferimento](mpeg1.mpg.framemd5) | 320 × 180 | 30 | NV12 | Interna | No |
| [mpeg2-422.mkv](mpeg2-422.mkv) | [riferimento](mpeg2-422.mkv.framemd5) | 320 × 180 | 6 | — | Fuori da kVideoCases | — |
| [mpeg2-422.mpg](mpeg2-422.mpg) | [riferimento](mpeg2-422.mpg.framemd5) | 320 × 180 | 4 | — | Fuori da kVideoCases | — |
| [mpeg2-422.mxf](mpeg2-422.mxf) | [riferimento](mpeg2-422.mxf.framemd5) | 320 × 180 | 15 | YUY2 | Interna | No |
| [mpeg2-interlaced.ts](mpeg2-interlaced.ts) | [riferimento](mpeg2-interlaced.ts.framemd5) | 320 × 180 | 15 | NV12 | Percorso ordinario | No |
| [mpeg2.mpg](mpeg2.mpg) | [riferimento](mpeg2.mpg.framemd5) | 320 × 180 | 30 | NV12 | Interna | No |
| [mpeg2.ts](mpeg2.ts) | [riferimento](mpeg2.ts.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | No |
| [msrle-palettes.avi](msrle-palettes.avi) | [riferimento](msrle-palettes.avi.framemd5) | 320 × 180 | 4 | — | Fuori da kVideoCases | — |
| [msrle.avi](msrle.avi) | [riferimento](msrle.avi.framemd5) | 320 × 180 | 4 | RGB32 | Percorso ordinario | Sì |
| [png.mov](png.mov) | [riferimento](png.mov.framemd5) | 320 × 180 | 4 | RGB32 | Percorso ordinario | Sì |
| [prores-422hq.mov](prores-422hq.mov) | [riferimento](prores-422hq.mov.framemd5) | 320 × 180 | 6 | Y210 | Percorso ordinario | No |
| [prores-interlaced.mov](prores-interlaced.mov) | [riferimento](prores-interlaced.mov.framemd5) | 320 × 178 | 6 | Y210 | Percorso ordinario | No |
| [qtrle.mov](qtrle.mov) | [riferimento](qtrle.mov.framemd5) | 320 × 180 | 4 | RGB32 | Percorso ordinario | Sì |
| [recording.mp4](recording.mp4) | [riferimento](recording.mp4.framemd5) | 320 × 180 | 30 | NV12 | Interna | Sì |
| [recording.webm](recording.webm) | [riferimento](recording.webm.framemd5) | 320 × 180 | 30 | NV12 | Interna | Sì |
| [rv20.rm](rv20.rm) | [riferimento](rv20.rm.framemd5) | 352 × 288 | 30 | NV12 | Interna | No |
| [smc.mov](smc.mov) | [riferimento](smc.mov.framemd5) | 320 × 180 | 4 | RGB32 | Percorso ordinario | Sì |
| [snow.avi](snow.avi) | [riferimento](snow.avi.framemd5) | 320 × 180 | 10 | NV12 | Interna | Sì |
| [sorenson.flv](sorenson.flv) | [riferimento](sorenson.flv.framemd5) | 320 × 180 | 30 | NV12 | Interna | No |
| [speedhq.mov](speedhq.mov) | [riferimento](speedhq.mov.framemd5) | 320 × 180 | 2 | YUY2 | Interna | No |
| [targa.mov](targa.mov) | [riferimento](targa.mov.framemd5) | 320 × 180 | 2 | RGB32 | Interna | Sì |
| [theora.ogv](theora.ogv) | [riferimento](theora.ogv.framemd5) | 320 × 180 | 10 | NV12 | Interna | Sì |
| [utvideo-rgb.avi](utvideo-rgb.avi) | [riferimento](utvideo-rgb.avi.framemd5) | 320 × 180 | 4 | RGB32 | Interna | Sì |
| [vc1.m2ts](vc1.m2ts) | [riferimento](vc1.m2ts.framemd5) | 320 × 180 | 15 | NV12 | Interna | Sì |
| [vc1.mkv](vc1.mkv) | [riferimento](vc1.mkv.framemd5) | 320 × 180 | 15 | NV12 | Percorso ordinario | Sì |
| [vp8.webm](vp8.webm) | [riferimento](vp8.webm.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [vp9-profile0.webm](vp9-profile0.webm) | [riferimento](vp9-profile0.webm.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | Sì |
| [vp9-profile2.webm](vp9-profile2.webm) | [riferimento](vp9-profile2.webm.framemd5) | 320 × 180 | 30 | P010 | Percorso ordinario | Sì |
| [xvid.avi](xvid.avi) | [riferimento](xvid.avi.framemd5) | 320 × 180 | 30 | NV12 | Percorso ordinario | No |
| [yuyv.avi](yuyv.avi) | [riferimento](yuyv.avi.framemd5) | 160 × 90 | 2 | YUY2 | Interna | Sì |
| [zlib.avi](zlib.avi) | [riferimento](zlib.avi.framemd5) | 320 × 180 | 4 | RGB32 | Interna | Sì |

</details>

<a id="sezione-03"></a>

Il campione aggiuntivo [HEVC Main 12 grande](hevc-420-12-large.mp4) (2560 × 1440, 12 fotogrammi) e il [controllo piccolo](hevc-420-12.mp4) sono usati da `GraphicsCard.GetsHelpWithLargeMain12`, fuori dalla matrice dei 61 ingressi. Il test confronta i valori dei tre piani a dodici bit e gli istanti di presentazione con il decoder software. Non confronta un’immagine già ridotta a 8 o 10 bit.

## Come interpretare una divergenza

1. **Confronto indipendente.** Il generatore usa un’altra build di FFmpeg e converte al formato previsto. La prova confronta i fotogrammi e richiede tempi crescenti. Sulle build a 32 bit i casi non esatti possono essere saltati perché i riferimenti sono generati a 64 bit. È una decisione di copertura, non un esito positivo.
2. **Transport stream.** Per i TS il numero di immagini fornite dal lettore di Windows è stimato dai campioni con tempo valido. Il controllo ammette una sola immagine in meno rispetto al riferimento e può riallineare la sequenza. Una perdita ulteriore non è coperta da questa eccezione.
3. **Percorso GPU.** Il confronto fra processore e texture controlla provenienza, tempi e PSNR. I due limiti presenti nella suite sono 100 dB per i casi esatti e 40 dB per gli altri. Una scheda assente o un formato non disponibile possono causare uno skip: registrarlo separatamente dall’esito della CPU.
4. **Tavolozze che cambiano.** `msrle-palettes.avi` deve passare alla sorgente interna, perché quella di Windows annuncia il cambio dei colori ma non quelli nuovi. Le immagini vanno confrontate con il riferimento anche dopo un salto; con la sorgente di Windows si verifica soltanto che la riproduzione arrivi alla fine.
5. **Salti.** Neppure `movie-long.flv` ha un riferimento: dura dieci secondi invece di uno perché la prova salta venticinque volte da un punto all’altro. In un filmato di un secondo la traccia audio finirebbe subito, e un salto in quel preciso istante può fermare il motore di Windows anche quando il file lo apre lui.
6. **Suoni che si perdono in silenzio.** `flac.flac` verifica che il file resti ai componenti di Windows, `aac-51-side.mp4` e `aac-51-side.ts` che non ci restino: Windows li apre senza errori ma non ne esce alcun suono. In questi casi conta la durata del suono ottenuto, non l’assenza di errori.
7. **Ordine delle immagini negli AVI.** `h264.avi` ha B-frame e deve passare alla sorgente interna, `h264-no-b.avi` deve restare a Windows. Per ogni `.avi` la prova controlla anche che l’immagine n-esima cada a n volte la durata di una.
8. **Sottotitoli.** `subtitles.mkv` contiene tutte le forme previste, `subtitles.mp4` e `subtitles.webm` il testo che le sorgenti di Windows ignorano, `subtitles.m2ts` le immagini di un Blu-ray, divise in pezzi come sul disco, e `long-subtitle.m2ts` una che resta per dodici secondi. `broadcast.ts` ha due pagine di televideo annunciate e immagini DVB; `teletext.ts` ha le stesse pagine, ma annuncia solo quella iniziale. In `subtitles.vob` i sottotitoli arrivano dopo sei secondi, dove FFmpeg all’apertura non guarda più; `ReadSilentDvd` li sposta in memoria di altri 4 MiB. Le frasi e gli istanti attesi sono nel [test](../subtitle_test.cpp), non in un file di riferimento.
9. **Dolby Vision.** `dolby-vision-5.mp4` (HEVC) e `dolby-vision-10.mkv` (AV1) contengono quattro volte la stessa immagine, ogni volta con istruzioni di tipo diverso. `dolby-vision-hdr10.mp4` mostra ciò che ne deve uscire. Sono codificati senza perdita, ma i valori vengono arrotondati sia nel file sia dopo la conversione: per questo il confronto ammette due livelli di differenza su 1023.
10. **File troppo corti per Windows.** Tutti i `.mpg` di questa cartella devono passare alla sorgente interna, perché quella di Windows vuole vedere 3 MiB. La prova `RescueHandler.LeavesLongFilesFromDvds` allunga in memoria un file con pacchetti vuoti e verifica che allora resti a Windows; `RescueHandler.KnowsWhatWindowsSeesInBroadcasts` fa lo stesso con 256 KiB e cambia il modo in cui l’audio di `movie-mpeg2-ac3.ts` viene annunciato.
11. **Suoni che Windows non trova.** `truehd.m2ts`, `aac.m2ts`, `opus.ts`, `alac.mp4` e `ac3.mov` durano due decimi di secondo: servono solo a decidere chi apre il file. In `aac.m2ts` nessuna tabella dice di che formato si tratta.
12. **VC-1.** `vc1.m2ts` è fatto come su un Blu-ray, `vc1.mkv` come lo scrive FFmpeg, senza il byte che il decoder di Windows pretende davanti alle intestazioni.
13. **Immagini e audio.** Le immagini includono orientamenti, riflessione, tessere, trasparenza e spazio colore. Hanno criteri distinti dal video. Tutte, in qualunque formato, devono somigliare a `picture.png`, a `picture-alpha.png` o, se non sono compresse, a `picture-half.png`. Alcune sono scritte apposta in modo insolito: `picture-alpha.exr` ha l’immagine finita nella seconda parte accanto a una delle luci, `picture.exr` usa i primari BT.2020, `picture-half.dpx` è la densità di un negativo, `picture-half.tga` ha un quarto canale di soli zeri che non va preso per trasparenza, `picture-missing.psd` contiene soltanto l’anteprima. Fra le foto RAW, `picture.gpr` è compressa come nelle GoPro e specchiata, e `picture-camera.dng` contiene una casa in un prato con una foto finita di un quarto dei pixel: quella sviluppata dal sensore, storta e scura ai bordi, le deve somigliare. Fra i file di GIMP, `picture-half-groups.xcf` è fatto di gruppi e differenze che si annullano, e `picture-half-light.xcf` somma due metà della luce; in `picture-half-dull.dds` l’ultimo canale è tutto zero, e a prenderlo per opacità non si vedrebbe niente. Le tracce audio usano toni sintetici, compresi segnali diversi per i canali 5.1: controllare ordine e missaggio oltre alla durata. `opus-51.opus` (Ogg) e `opus-51.mkv` (Matroska) hanno gli stessi toni: 220, 330, 440, 60, 550 e 660 Hz, nell’ordine dei canali di Windows. Il test diretto controlla i sei canali separati, quello di installazione controlla la decodifica in entrambi i contenitori.
14. **Programmi.** `two-programs.ts` contiene due programmi, come la registrazione di un canale intero. I test ne spostano gli orologi in memoria, quindi il file resta uno solo.
15. **Etichette.** `tagged.aiff` ha tutti i dati che un programma per la musica scrive in un file, con due artisti, una lettera accentata e una copertina ricavata da `picture.png`; `tagged.opus` ha gli stessi dati, che in un file Ogg appartengono al flusso e non al contenitore. Le etichette APE, comuni nei formati senza perdita, le aggiunge in memoria il [test](../property_test.cpp).
16. **Registrazioni interrotte.** `recording.mp4` è fatto di frammenti e `recording.webm` non dice quanto dura né dove si trovano i suoi istanti, come quelli che scrive un browser. Durata e salti devono risultare giusti lo stesso; il [test](../recording_test.cpp) prova anche file tagliati a metà, senza indice o senza contenitore. `late.wmv` e `late.mkv` cominciano dopo cento secondi, come ciò che si registra da una diretta o si taglia da un film: devono partire subito. `movie.wmv` resta a Windows, finché il test non ne cancella la durata come in una diretta.
17. **Filmati con il lucchetto.** `locked.mp4` è cifrato con una chiave inventata e deve restare a Windows, che sa dire che cosa manca.
18. **Musica fatta di note.** `music.mod` viene da un *tracker*, `music.nsf` (due brani) e `music.vgz` (compresso) da due console: si controllano l’altezza dei suoni, la durata e il passaggio da un brano all’altro. `song.kar` è l’inizio di «Fra Martino» in MIDI, con le parole: nel file non c’è alcun suono, lo produce il sintetizzatore del progetto con gli strumenti di Windows.
19. **Formati rari.** Uno per famiglia: `asv2.avi`, `dirac.mkv`, `snow.avi`, `zlib.avi`, `jpegls.avi`, `flashsv.flv`, `speedhq.mov`, `roq.roq`, `adx.adx`, `sbc.sbc`, `mlp.mlp` e `s302m.ts`. Gli altri decoder sono gli stessi di FFmpeg e si provano con la sua raccolta, che qui non c’è perché è troppo grande.
20. **Contenitori e nomi insoliti.** `movie.swf` è un filmato Flash, `movie.wtv` una registrazione di Windows Media Center, `gif.mov` e `targa.mov` sono film fatti di immagini, `yuyv.avi` chiama in un altro modo un formato che Windows conosce, e `languages.mkv` ha due suoni di cui raccomanda il secondo. Da `movie.avi`, `movie.rm`, `pcm.mov` e `aac.ts` il [test](../structure_test.cpp) ricava in memoria i file che si incontrano davvero: senza indice e danneggiati, con parti dal nome sbagliato, divisi per velocità di collegamento, con un pacchetto per ogni campione.

<a id="sezione-04"></a>

## Rigenerazione mirata e dipendenze

Il [generatore audio/video](generate.ps1) accetta `-FFmpeg`, `-OutputDirectory` e un selettore `-Name`. Usa anche `ffprobe` per individuare il formato dei pixel. I test non richiedono la rigenerazione di tutti i campioni. Per isolare un cambiamento usare una destinazione di lavoro separata e confrontare il risultato prima di sostituire gli originali.

Il flusso ruotato usa come sorgente [hevc-main.mp4](hevc-main.mp4) nella directory di uscita; il riferimento va predisposto anche se si seleziona solo il derivato. Le immagini AVIF usano il [motivo visivo di riferimento](picture.png). Il [generatore di immagini](generate_pictures.py) richiede Pillow e pillow-heif e costruisce una figura asimmetrica 320 × 240 con gradienti. L’asimmetria rende rilevabili trasposizioni, riflessioni e spostamenti delle tessere.

Le immagini negli altri formati vengono da un [secondo generatore](generate_other_pictures.py), che richiede NumPy, Pillow e `cjxl`, il codificatore di libjxl. Quasi tutti i file li scrive da sé, byte per byte, perché le librerie sanno produrre solo le varianti comuni. Fanno lo stesso i generatori delle [foto RAW](generate_raw_photos.py), delle [immagini mediche](generate_scans.py), dei [file a livelli](generate_layers.py) di GIMP, Krita e OpenRaster e delle [texture](generate_textures.py), a cui bastano NumPy e Pillow. `preview.clip` è [un database](generate_previews.py) come quelli di Clip Studio Paint, con l’immagine su più pagine.

I filmati con sottotitoli vengono dal [generatore dedicato](generate_subtitles.py), che richiede soltanto `ffmpeg` con libx264 e libvpx: disegna da sé i sottotitoli dei Blu-ray, da cui FFmpeg ricava quelli dei DVD e delle trasmissioni, e scrive le pagine di televideo, che FFmpeg sa solo copiare.

I filmati Dolby Vision vengono da un [altro generatore](generate_dolby_vision.py), che richiede NumPy e un `ffmpeg` con libx265 e libaom. Nessun codificatore libero produce il profilo 5: lo script disegna l’immagine, la converte nello spazio colore giusto e scrive nel flusso le istruzioni per tornare indietro.

La musica la scrive byte per byte il [suo generatore](generate_music.py), che non richiede altro che Python: così nella repository non ce n’è di nessun altro.

I filmati AV2 vengono dal [loro generatore](generate_av2.py), che richiede due programmi della Alliance for Open Media da compilare: `svtav2` e `av2_mux`. Il riferimento non viene da un secondo decoder, ma dalle immagini che il codificatore stesso si aspetta di veder uscire. In `av2-main.ivf` metà delle immagini non ha un pacchetto proprio, `av2-cropped.ivf` è lo stesso filmato con un bordo da non mostrare, e `av2-stereo.obu` è per due occhi: si deve vedere solo il primo.

Neppure per il VC-1 esiste un codificatore libero: il [suo generatore](generate_vc1.py) fa comprimere il motivo di prova a Windows, poi con `ffmpeg` riporta il flusso alla forma che ha su un disco.

Per aggiungere una copertura documentare il difetto, il campione minimo riproducibile, il formato di uscita e la suite che lo usa. Evitare materiale di terzi o privato. La matrice riporta dichiarazioni e risorse presenti, non l’esecuzione di GoogleTest o di FFmpeg.
