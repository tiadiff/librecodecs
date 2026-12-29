# HEVC, HEIC, & More LibreCodec · architettura e integrazione Windows

Guida tecnica italiana al progetto C++20. LibreCodec integra lettori e decodificatori in componenti già usati dalle applicazioni Windows: non è un player, un transcoder o una suite di conversione.

*In English: [Architecture](architecture.md) · [Performance](performance.md) · [Troubleshooting](troubleshooting.md)*

**In questa pagina**  
[Progetti e varianti](#sezione-01) · [Dove inizia una riproduzione](#sezione-02) · [Organizzazione del codice](#sezione-03) · [Contratto di flusso e dispositivi grafici](#sezione-04) · [Un’unica mappa dei formati](#sezione-05) · [Build riproducibile dalla radice del progetto](#sezione-06) · [Diagnosi senza alterare la configurazione](#sezione-07) · [Limiti e pubblicazione](#sezione-08)

[README del progetto](../README.md)  ·  [Introduzione italiana](../README.it.md)  ·  [Architettura originale](architecture.md)  ·  [Diagnosi](troubleshooting.md)  ·  [Politica di firma](code-signing.md)  ·  [Sviluppo](../CONTRIBUTING.md)

```mermaid
flowchart LR
I["Flusso di byte"] --> S["Sorgente MF"] --> P["PacketReader"] --> D["Decoder FFmpeg"]
D --> F["FrameWriter"] --> A["Applicazione"]
H["Immagini fisse"] --> W["WIC e miniature"] --> A
```

<a id="sezione-01"></a>

## Progetti e varianti

| Ramo | Scopo e stato |
| --- | --- |
| [LibreCodec · lettura, negoziazione e uscita video](../src/README.md) | Sottotipi e filtri per traccia, palette AVI e QuickTime, trasformazioni, verifica delle texture Direct3D e trasferimento dei fotogrammi al chiamante. |
| [LibreCodec · controllo, installazione e distribuzione](../tools/README.md) | Percorso dall’utility lcctl agli artefatti di release. Distingue la diagnosi in lettura dalle operazioni che cambiano lo stato del sistema e dalla verifica del pacchetto completo. |
| [LibreCodec · suite di regressione multimediale](../tests/README.md) | La suite GoogleTest verifica separatamente il supporto dei formati, le trasformazioni, la sorgente di riproduzione, la resa delle immagini e la decodifica audio/video. Questa cartella non è un progetto CMake autonomo. |

<a id="sezione-02"></a>

## Dove inizia una riproduzione

L’applicazione chiama Media Foundation per una risorsa. Windows sceglie il gestore del flusso di byte, normalmente in funzione dell’estensione o del tipo di contenuto. Un contenitore già gestito dal sistema può usare un decodificatore aggiuntivo per le tracce che espone; un nuovo decoder, invece, non può recuperare una traccia che il lettore del contenitore non rende visibile. È la prima distinzione da fare nella diagnosi. Per i file MP4, QuickTime, Matroska, AVI, MPEG (flussi di trasporto e di programma), AAC e FLAC presenti sul computer o in rete locale interviene prima il [gestore di soccorso](../src/source/rescue.cpp): legge l’inizio del file e se ne fa carico soltanto se Windows lo aprirebbe senza riuscire a riprodurlo, senza farne sentire l’audio, senza vederne i sottotitoli o perdendone le immagini dove l’orologio della registrazione ricomincia, oppure se non lo riconoscerebbe per come è stato scritto.

La sorgente descrive i flussi e consegna campioni compressi. La trasformazione negozia il tipo, riceve il campione, prepara i pacchetti e restituisce i fotogrammi o i campioni audio nel formato richiesto. `PacketReader` adatta i confini dei campioni a quelli del decoder. L’uscita del decoder video passa a `FrameWriter`, che distingue memoria di sistema e texture. Una singola lettura del file non corrisponde necessariamente a un fotogramma visualizzabile.

<a id="sezione-03"></a>

## Organizzazione del codice

| Componente | Responsabilità e invarianti |
| --- | --- |
| [common](../src/common) | Integrazione con FFmpeg, flussi Windows e diagnostica. Lo stato della risorsa deve sopravvivere alle chiamate che lo usano. |
| [source](../src/source) | Gestori del byte stream, demultiplexing, descrizione dei flussi, coda di lavoro e sorgente Media Foundation; scelta dei file di Windows da prendere in carico. |
| [subtitles](../src/subtitles) | Sottotitoli: lettura del televideo, conversione di testi e immagini nelle forme che Windows sa mostrare, ricerca di quelli che il file non annuncia e consegna al lettore. |
| [codecs](../src/codecs) | Tabella dei formati, lettura dei pacchetti, istante in cui mostrare ogni immagine, metadati e conversioni relative al colore. Uscita del decodificatore separata dal contratto MFT. |
| [transforms](../src/transforms) | Adattatori MFT audio/video e consegna del risultato al chiamante; negoziazione e disponibilità di ingresso e uscita. |
| [image](../src/image) | Tabella dei formati di immagine e un lettore per ciascuna famiglia: HEIC e AVIF, JPEG XL, Photoshop, e quelli che decodifica FFmpeg, dall’OpenEXR al Targa. Immagini tramite WIC e provider delle miniature per Explorer. Una miniatura può venire dall’anteprima contenuta nella foto: non dimostra che sia disponibile la decodifica completa. |
| [dll](../src/dll) | Punti di ingresso COM ed esportazioni. |
| [setup](../src/setup) | Supporto rilevato sulla macchina, contenitori, registrazione dei componenti, permessi ed elenchi dei componenti approvati dall’utente. |
| [lcctl](../tools/lcctl) | Programma di controllo: installazione, stato dei formati e prova di un file. |

<a id="sezione-04"></a>

## Contratto di flusso e dispositivi grafici

La trasformazione lavora appena riceve un campione e accetta il successivo solo quando non resta un risultato da consegnare. Questa regola evita di dichiarare contemporaneamente che il chiamante deve attendere e che può continuare a inviare dati. Per diagnosticare un arresto separare negoziazione dei tipi, disponibilità di ingresso, attesa di uscita e drenaggio dei fotogrammi ritardati. Un seek del contenitore e lo svuotamento dello stato del decoder non sono sinonimi.

Quando l’applicazione offre un dispositivo Direct3D 11 e il driver accetta il flusso, il percorso può mantenere le superfici sulla GPU. L’architettura descrive un recupero software in caso di perdita del percorso hardware: i pacchetti dal fotogramma chiave più recente vengono riprocessati sul processore. La disponibilità del codec in tabella non promette accelerazione per ogni profilo, profondità di bit o dispositivo. Per confrontare due esiti tenere costanti flusso, tratto temporale e formato di uscita.

### Profili video e disponibilità delle superfici

Per un flusso H.264 a 10 bit distinguere il contenitore aperto da Windows dalla [sorgente interna e dalla relativa negoziazione](../src/README.md). La seconda sceglie un identificatore privato per un profilo che il decoder di Windows accetterebbe per poi fallire: per questo il gestore di soccorso le affida i file con H.264 a 10 bit, 4:2:2 o 4:4:4. Su Direct3D il controllo non si limita alle capacità dichiarate: la libreria prova a creare texture nei formati candidati prima di proporli. Problemi di sottotipo all’ingresso e problemi di layout all’uscita richiedono quindi prove diverse.

<a id="sezione-05"></a>

## Un’unica mappa dei formati

La tabella dei codec associa i formati ai loro identificatori. Registrazione, trasformazioni e diagnostica devono essere coerenti con quella mappa. Un identificatore privato usato dalla sorgente del progetto non è necessariamente prodotto da un demultiplexer di sistema. L’overlay vcpkg seleziona esplicitamente i componenti FFmpeg necessari: non è la configurazione completa della distribuzione FFmpeg. La [ricetta](../ports/ffmpeg-decoders/portfile.cmake) prende il ramo 9.1 in un punto preciso e vi applica le [correzioni successive](../ports/ffmpeg-decoders/later-corrections.patch) degli sviluppatori, quasi tutte per file danneggiati, più alcune modifiche proprie, fra cui quelle per l’[OpenEXR](../ports/ffmpeg-decoders/exr.patch), per i [dati Dolby Vision nell’AV1](../ports/ffmpeg-decoders/av1-metadata.patch) e per la [velocità dei filmati JPEG 2000](../ports/ffmpeg-decoders/jpeg2000-films.patch). Le immagini ferme hanno una [tabella separata](../src/image/picture_formats.cpp), da cui derivano riconoscimento, registrazione WIC e voci di Explorer.

<details>
<summary>Componenti selezionati dalla configurazione FFmpeg</summary>

| Gruppo | Voci | Identificatori nella lista CMake |
| --- | --- | --- |
| `LC_VIDEO_DECODERS` | 78 | `hevc`, `av1`, `libdav1d`, `vvc`, `vp9`, `vp8`, `vp7`, `mpeg1video`, `mpeg2video`, `mpeg4`, `msmpeg4v1`, `msmpeg4v2`, `msmpeg4v3`, `h261`, `h263`, `h263i`, `h263p`, `h264`, `flv`, `mjpeg`, `mjpegb`, `amv`, `sp5x`, `cavs`, `vc1`, `prores`, `dnxhd`, `cfhd`, `ffv1`, `huffyuv`, `ffvhuff`, `utvideo`, `magicyuv`, `lagarith`, `hq_hqa`, `hqx`, `v210`, `r210`, `r10k`, `jpeg2000`, `png`, `dvvideo`, `hap`, `aic`, `speedhq`, `apv`, `rawvideo`, `theora`, `vp3`, `vp4`, `vp5`, `vp6`, `vp6a`, `vp6f`, `flashsv`, `flashsv2`, `svq1`, `svq3`, `qtrle`, `rpza`, `smc`, `cinepak`, `indeo2`, `indeo3`, `indeo4`, `indeo5`, `msrle`, `msvideo1`, `tscc`, `tscc2`, `zmbv`, `cscd`, `fraps`, `rv10`, `rv20`, `rv30`, `rv40`, `rv60` |
| `LC_AUDIO_DECODERS` | 78 | `ac3`, `eac3`, `dca`, `truehd`, `mlp`, `aac`, `aac_latm`, `mp1float`, `mp2float`, `mp3float`, `opus`, `vorbis`, `flac`, `alac`, `ape`, `wavpack`, `tta`, `tak`, `mpc7`, `mpc8`, `shorten`, `als`, `dsd_lsbf`, `dsd_msbf`, `dsd_lsbf_planar`, `dsd_msbf_planar`, `dst`, `cook`, `sipr`, `ra_144`, `ra_288`, `ralf`, `qdm2`, `qdmc`, `atrac1`, `atrac3`, `atrac3al`, `atrac3p`, `atrac3pal`, `amrnb`, `amrwb`, `speex`, `nellymoser`, `gsm`, `gsm_ms`, `g723_1`, `g729`, `ilbc`, `qcelp`, `truespeech`, `pcm_alaw`, `pcm_mulaw`, `pcm_bluray`, `pcm_dvd`, `pcm_u8`, `pcm_s8`, `pcm_s16le`, `pcm_s16be`, `pcm_s16le_planar`, `pcm_s16be_planar`, `pcm_s24le`, `pcm_s24be`, `pcm_s24le_planar`, `pcm_s32le`, `pcm_s32be`, `pcm_s32le_planar`, `pcm_f32le`, `pcm_f32be`, `pcm_f64le`, `pcm_f64be`, `adpcm_ima_wav`, `adpcm_ima_qt`, `adpcm_ima_amv`, `adpcm_ms`, `adpcm_swf`, `adpcm_yamaha`, `adpcm_g722`, `adpcm_g726` |
| `LC_SUBTITLE_DECODERS` | 2 | `dvbsub`, `dvdsub` |
| `LC_PICTURE_DECODERS` | 9 | `targa`, `qoi`, `pcx`, `ppm`, `sgi`, `sunrast`, `dpx`, `exr`, `hdr` |
| `LC_HWACCELS` | 12 | `hevc_d3d11va2`, `av1_d3d11va2`, `vp9_d3d11va2`, `mpeg2_d3d11va2`, `h264_d3d11va2`, `vc1_d3d11va2`, `hevc_d3d11va`, `av1_d3d11va`, `vp9_d3d11va`, `mpeg2_d3d11va`, `h264_d3d11va`, `vc1_d3d11va` |
| `LC_DEMUXERS` | 56 | `matroska`, `mov`, `avi`, `flv`, `ogg`, `mpegts`, `mpegps`, `mxf`, `gxf`, `rm`, `nut`, `nsv`, `wtv`, `dv`, `ivf`, `obu`, `av1`, `hevc`, `h264`, `vvc`, `h261`, `h263`, `m4v`, `mpegvideo`, `mjpeg`, `cavsvideo`, `yuv4mpegpipe`, `aac`, `loas`, `ac3`, `eac3`, `dts`, `dtshd`, `truehd`, `mlp`, `mp3`, `flac`, `ape`, `wv`, `tta`, `tak`, `mpc`, `mpc8`, `shorten`, `aiff`, `au`, `caf`, `wav`, `w64`, `voc`, `amr`, `dsf`, `iff`, `oma`, `qcp`, `gsm` |
| `LC_PARSERS` | 38 | `aac`, `aac_latm`, `ac3`, `amr`, `av1`, `cavsvideo`, `cook`, `dca`, `dnxhd`, `dvaudio`, `dvbsub`, `dvdsub`, `ffv1`, `flac`, `g723_1`, `g729`, `gsm`, `h261`, `h263`, `h264`, `hevc`, `jpeg2000`, `mjpeg`, `mlp`, `mpeg4video`, `mpegaudio`, `mpegvideo`, `opus`, `prores`, `rv34`, `sipr`, `tak`, `vc1`, `vorbis`, `vp3`, `vp8`, `vp9`, `vvc` |
| `LC_BITSTREAM_FILTERS` | 9 | `null`, `extract_extradata`, `aac_adtstoasc`, `av1_frame_merge`, `vp9_superframe_split`, `h264_mp4toannexb`, `hevc_mp4toannexb`, `vvc_mp4toannexb`, `mpeg4_unpack_bframes` |

</details>

<a id="sezione-06"></a>

## Build riproducibile dalla radice del progetto

Sono richiesti Windows, MSVC, CMake almeno 3.25, Ninja e la toolchain vcpkg prevista dal progetto. La documentazione di sviluppo richiede un percorso privo di spazi per la compilazione di FFmpeg. La variabile di ambiente `VCPKG_ROOT` deve indicare il checkout con la baseline richiesta. Il preset base è nascosto; i preset di compilazione disponibili sono `x64`, `x86` e `x64-debug`. Selezionare un prompt di sviluppo coerente con l’architettura del target.

```powershell
cmake --preset x64
cmake --build --preset x64
ctest --preset x64
```

Il progetto definisce la libreria statica `lc_core`, la DLL `librecodecs` e il programma `lcctl`. L’opzione di test abilita GoogleTest e il target `lc_tests`; l’opzione per trattare gli avvisi come errori è distinta. Lo script di build della radice gestisce anche il percorso di distribuzione. I comandi sono riportati per lo sviluppo: questa documentazione non certifica una build locale o la riuscita dei test.

### Due procedure di compilazione

I comandi manuali qui sopra presuppongono una toolchain già inizializzata. Lo [script di progetto](../build.ps1) prepara invece vcpkg alla baseline scelta, seleziona gli strumenti per ciascun target e ricrea la cartella di distribuzione. Consultare la [guida a controllo e rilascio](../tools/README.md) prima di confezionare una versione: la directory compilata non è ancora un archivio di release verificato.

<a id="sezione-07"></a>

## Diagnosi senza alterare la configurazione

`lcctl version` distingue la versione della libreria da quella del backend. `lcctl status` indica il supporto rilevato; `lcctl probe` decodifica un file proprio e noto come farebbe un’applicazione e, ripetuto con `--cpu`, permette il confronto con la decodifica sul solo processore. Prima di intervenire sul sistema distinguere il risultato di questi controlli dall’effettiva scelta fatta da un’applicazione con codec interni.

L’installazione e la disinstallazione modificano la registrazione Windows. La modalità `--all-users` richiede un amministratore e copre anche i programmi avviati come amministratore e le app Store; gli elenchi dei componenti approvati, da cui dipendono queste ultime e il soccorso dei file, restano separati per ogni utente, che li attiva eseguendo una volta `lcctl install`. Le estensioni HEIF di Microsoft non vengono sostituite: continuano ad aprire le immagini, con i decoder di quell’elenco. I decoder delle estensioni dello Store mantengono la precedenza e LibreCodec subentra quando mancano. Consultare il documento principale e la guida di diagnosi prima di scegliere. Nessuna di queste operazioni è necessaria per leggere o modificare le fonti. La presenza delle estensioni HEIF Microsoft, l’architettura del processo e il contesto delle app Store influenzano quale componente viene caricato.

<a id="sezione-08"></a>

## Limiti e pubblicazione

La documentazione di progetto segnala i video dal web, che restano a Windows anche quando non li riproduce, i sottotitoli che non vengono offerti (televideo arabo ed ebraico, Windows 10 prima della versione 2004) e Dolby Vision, che viene reso come HDR10 o HLG senza l’adattamento dinamico allo schermo. Le immagini, comprese quelle ad alta gamma dinamica e quelle che memorizzano la luce, escono con 8 bit per colore. I contenuti protetti non sono supportati. I moduli vengono caricati da altre applicazioni: non includere componenti superflui e valutare ogni nuovo formato con materiale di prova autorizzato.

Le versioni pubblicate sono compilate da GitHub Actions a partire dal tag, senza riutilizzare dipendenze già compilate; accanto al pacchetto si trovano i sorgenti di FFmpeg impiegati. I file non sono ancora firmati, quindi Windows avvisa prima di avviarli; `gh attestation verify` permette di controllarne la provenienza. Prima della pubblicazione Microsoft Defender, regolato per essere più sospettoso del solito, controlla l’archivio e il suo contenuto: se trova qualcosa la versione non esce. La [politica di firma](code-signing.md) dice che cosa contiene una versione, dove viene compilata e chi la approva.

Il manifesto indica MIT per il progetto. Le dipendenze hanno licenze e obblighi distinti; consultare le note di terze parti e verificare l’eventuale disciplina dei brevetti prima di distribuire binari. Per questioni di sicurezza seguire il canale del progetto, non allegare materiale privato a una segnalazione pubblica.

[Licenza](../LICENSE)  ·  [Terze parti](../THIRD-PARTY-NOTICES.txt)  ·  [Segnalazioni](../SECURITY.md)  ·  [Mappa dei formati](../src/codecs/codec_table.cpp)  ·  [Overlay FFmpeg](../ports/ffmpeg-decoders/components.cmake)
