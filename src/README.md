# LibreCodec · lettura, negoziazione e uscita video

[← LibreCodec · architettura e integrazione Windows](../docs/README.md)

Sottotipi e filtri per traccia, palette AVI e QuickTime, trasformazioni, verifica delle texture Direct3D e trasferimento dei fotogrammi al chiamante.

*In English: [Architecture](../docs/architecture.md)*

**In questa pagina**  
[Le tre scelte che precedono il primo fotogramma](#sezione-01) · [Identificazione dei profili fuori dal caso comune](#sezione-02) · [Video indicizzato: perché un byte non è sempre luminanza](#sezione-03) · [Negoziazione video e disponibilità effettiva del dispositivo](#sezione-04) · [Immagine fissa, miniature e trasparenza](#sezione-05) · [Integrare una nuova voce senza rompere quelle esistenti](#sezione-06)

[Build dei target](../CMakeLists.txt)  ·  [Architettura originale](../docs/architecture.md)  ·  [Contratto della sorgente](../tests/source_test.cpp)  ·  [Trasformazioni in prova](../tests/transform_test.cpp)

<a id="sezione-01"></a>

## Le tre scelte che precedono il primo fotogramma

Un errore di apertura non identifica da solo il componente guasto. Il contenitore deve prima diventare una serie di tracce. Una traccia deve poi avere un tipo che almeno una trasformazione accetta. Solo dopo si sceglie la rappresentazione delle immagini in memoria. Un’applicazione che implementa in proprio una di queste fasi può non passare da questa libreria.

```mermaid
flowchart TD
B["File o stream Windows"] --> H{"Chi apre il contenitore?"}
H -->|Sistema| N["Tracce offerte da Windows"]
H -->|LibreCodec| S["Demuxer e StreamType"]
S --> M["Tipo compresso MF"]
N --> M
M --> T["Trasformazione e PacketReader"]
T --> D["VideoDecoder"]
D --> W{"Uscita negoziata"}
W -->|RAM| R["Buffer e piani"]
W -->|D3D11| G["Texture supportata"]
```

### Contratti fra moduli

| Punto di lettura | Decisione di progetto | Errore da isolare |
| --- | --- | --- |
| [InputStream](common/input_stream.cpp) · [gestore MF](source/byte_stream_handler.cpp) | Fornire i byte al lettore e distinguere la fine effettiva dei dati dalla capacità del buffer. | Letture parziali, fine del file e dipendenza dalla posizione iniziale. |
| [Demuxer](source/demuxer.cpp) · [MediaSource](source/media_source.cpp) | Descrivere gli stream, selezionarli e associare ogni richiesta al campione prodotto. Le richieste passano dalla stessa coda delle altre chiamate: quella che arriva subito dopo un salto appartiene già alla nuova posizione. | Una traccia mancante non si corregge cambiando il formato di uscita del decoder. |
| [Soccorso](source/rescue.cpp) | Leggere le intestazioni dei file MP4, QuickTime, Matroska, AVI, WAV e Windows Media locali, e l’inizio di quelli MPEG, AAC e FLAC, e accettare solo quelli con flussi che Windows non riproduce, con sottotitoli che non vede, fatti in un modo che non riconosce o con tempi che cominciano tardi. | Il rifiuto è l’esito normale: il file prosegue con il lettore di Windows. |
| [Struttura dei file](source/structure.cpp) | Riconoscere i file di cui Windows conosce ogni formato, ma non come sono fatti: le parti di un AVI con un altro nome o danneggiate, i suoni di un DVD tutti nello stesso flusso, una foto davanti a un film, i dati di un Matroska compressi due volte. | Un rumore non è per forza un decoder sbagliato: Windows può annunciare il suono PCM di un disco e consegnare quello DTS. |
| [Annunci delle trasmissioni](source/program_map.cpp) | Leggere dalla tabella del programma il tipo e i descrittori con cui un `.ts` o un `.m2ts` presenta ogni flusso: Windows guarda solo quelli di un tipo che conosce. | Il formato riconosciuto da FFmpeg non basta: lo stesso Dolby Digital si sente o non esiste a seconda di come è annunciato. |
| [Orologio e linea del tempo](source/timeline.cpp) | Trovare in pochi punti di lettura dove l’orologio di una trasmissione o di un DVD torna indietro, e ricavarne durata e posizioni. | Una lettura isolata può essere danneggiata: contano solo quelle che si accordano con le vicine. |
| [Registrazioni interrotte](source/recording.cpp) | Ricavare durata e posizioni da un file che non le dichiara: i frammenti di un MP4, i gruppi di un Matroska con il loro istante. Negli altri casi `Demuxer` legge il file una volta, per un secondo al massimo. | Una durata assente non è un file danneggiato: chi registrava non ha fatto in tempo a scriverla, o non torna mai indietro, come i browser. |
| [Conversione dei sottotitoli](subtitles/subtitle_converter.cpp) · [consegna al lettore](subtitles/subtitle_feed.cpp) | Ricondurre ogni traccia a una delle quattro forme che Windows sa mostrare e farla offrire da un `MediaStreamSource` affiancato alla sorgente. | Una traccia assente dal menu non è una traccia che nessuno ha ancora scelto: le letture cominciano quando qualcuno la accende. |
| [Pagina di televideo](subtitles/teletext.cpp) · [alfabeti](subtitles/teletext_characters.cpp) | Ricostruire dai pacchetti di una trasmissione il testo dentro i riquadri di una pagina, con colori e posizione. | Una lettera sbagliata dipende di solito dall’alfabeto: lo indicano un pacchetto della pagina o, in mancanza, la lingua del flusso. |
| [Ricerca dei sottotitoli](subtitles/subtitle_search.cpp) | Trovare le pagine che un’emittente non annuncia e i flussi di un DVD che FFmpeg non ha ancora incontrato, leggendo pochi pezzi del file. | Solo su file locali e riposizionabili: una traccia che manca su un flusso di rete può esserci nella copia sul disco. |
| [File MIDI](midi/midi_file.cpp) · [sintetizzatore](midi/synthesizer.cpp) · [registrazione virtuale](midi/performance.cpp) | Trasformare le note in suono con gli strumenti di `gm.dls`, e presentare il risultato come un Matroska che si calcola secondo per secondo mentre viene letto. | Dimensione, frequenza e bitrate sono quelli della registrazione, non del file: per Esplora risorse conta `Demuxer::HasOnlyNotes()`. Senza il banco di suoni di Windows il file non si apre. |
| [Parole di una canzone](midi/words.cpp) · [schermata](midi/song_screen.cpp) · [caratteri](midi/text_painter.cpp) | Ricomporre i versi dalle sillabe, dare a ognuna la durata della nota che la accompagna e disegnare trenta immagini al secondo non compresse, che diventano la traccia video della registrazione. | Il lettore multimediale di Windows 11 non mostra sottotitoli sopra la musica: senza immagini il pulsante resta spento. Un’ispezione (`Purpose::Inspection`) non ne ha bisogno e non le riceve. |
| [Lingue e nomi delle tracce](source/language.cpp) | Tradurre i codici di lingua, dare a ogni traccia un nome distinguibile e partire con l’audio nella lingua dell’utente quando il file non ne consiglia uno solo (`DefaultStream`). | L’ordine delle tracce non è una scelta: Canale 5 annuncia l’inglese prima dell’italiano. |
| [Proprietà dei file](properties/file_properties.cpp) · [gestore per Explorer](properties/property_handler.cpp) | Dire a Esplora risorse durata, dimensioni, bitrate e tag, con gli stessi valori che riceve un lettore. Il gestore non legge nulla da sé: affida il file a un processo separato (`CLSID_PropertyReader`) e ne copia il risultato. | Un file senza proprietà può aver chiuso il processo che lo leggeva. Explorer resta in piedi, e il file dopo ne avvia un altro. |
| [Coda di lavoro](source/work_queue.cpp) · [StreamType](source/stream_type.cpp) | Separare consegna asincrona, descrizione iniziale, rotazione e metadati del formato. | Non scambiare una pausa con un arresto, né un seek con un nuovo file. |
| [Mappa dei codec](codecs/codec_table.cpp) · [PacketReader](codecs/packet_reader.cpp) | Identificare i sottotipi e adattare il confine dei campioni ai pacchetti per il decoder. | Un input può produrre più dati oppure ritardare l’uscita. |
| [Contratto della trasformazione](transforms/decoder_transform.cpp) · [Audio](transforms/audio_transform.cpp) | Separare il protocollo MF dalle scelte del backend. | Un drenaggio emette la coda; un flush la scarta. Verificare canali, frequenza e rappresentazione PCM separatamente. |
| [VideoDecoder](codecs/video_decoder.cpp) · [VideoTransform](transforms/video_transform.cpp) | Decodificare il bitstream e negoziare le uscite; reagire a variazioni effettive di dimensione o sottotipo. | Una texture disponibile non dimostra che il profilo compresso sia accelerato. |
| [PacketHistory](codecs/packet_history.cpp) | Ricordare i pacchetti dall’ultimo fotogramma chiave, perché un altro decodificatore possa continuare se la scheda grafica si arrende a metà del film. | Un’immagine già mostrata non deve uscire di nuovo e nessuna deve mancare: la riconosce il tempo oppure, dove manca, un numero. |
| [Lateness](transforms/lateness.cpp) · [TemporalLayer](codecs/temporal_layer.cpp) | In base al ritardo segnalato dal lettore, decidere per quali pacchetti consentire a FFmpeg di saltare immagini non di riferimento. | Il messaggio «the player is late» indica una richiesta, non il numero di fotogrammi saltati. Questo può ridurre il ritardo ma non garantisce il sincronismo. |
| [Istruzioni di Dolby Vision](codecs/dolby_vision.cpp) · [DolbyVisionConverter](transforms/dolby_vision_converter.cpp) | Leggere ciò che accompagna ogni immagine del profilo 5 e portarla in HDR10, dove si trova: sulla scheda grafica o in memoria. | Un’immagine viola e verde è decodificata bene: le istruzioni sono andate perse, oppure la decodifica un altro componente. |
| [FrameWriter](transforms/frame_writer.cpp) · [Colore](codecs/color.cpp) | Scrivere le superfici o i piani negoziati rispettando passo di riga e metadati. | Non confrontare il padding non visibile, né due layout differenti come sequenze di byte equivalenti. |
| [Texture decodificate](codecs/decoded_texture.cpp) · [TextureConverter](transforms/texture_converter.cpp) | Portare in memoria le immagini di una scheda grafica, mentre questa decodifica la successiva, o cambiarne il formato dove si trovano. | Un filmato 4:2:2 grande può arrivare in memoria pur essendo decodificato da una scheda: è quella del processore Intel, che aiuta quella del lettore. |
| [Esportazioni COM](dll/exports.cpp) | Rendere disponibile la libreria al programma ospite, desktop o Store. | La riuscita del caricamento desktop non prova l’accesso da un’app Store, che richiede classi registrate per tutti gli utenti e componenti approvati. |

<a id="sezione-02"></a>

## Identificazione dei profili fuori dal caso comune

La decisione riguarda la sorgente di LibreCodec. Non riscrive i tipi di un flusso già aperto da un demultiplexer di Windows; i file che questo non porterebbe alla riproduzione arrivano però alla sorgente interna tramite il [soccorso](source/rescue.cpp). Il demultiplexer interno prepara il filtro di bitstream e lo passa a `CreateStreamType`. La scelta `CanOthersDecode` distingue fra sottotipo preferito e sottotipo privato. Accettare un identificatore standard non garantisce infatti che il componente riconosca anche profondità, campionamento e disposizione delle intestazioni.

| Gruppo | Requisito previsto per il sottotipo preferito | Perché va controllato |
| --- | --- | --- |
| H.264 | Conversione attiva, verifica 4:2:0 fino a 8 bit e profilo non oltre High | Le intestazioni devono essere disponibili nella forma richiesta. Un MXF 4:2:2 a 10 bit non segue lo stesso percorso di un FLV H.264 compatibile. Oltre High c’è anche il video senza perdita. |
| HEVC | Conversione attiva, verifica 4:2:0 fino a 10 bit, profilo fra i primi tre e colori ordinari | Main10 4:2:0 e 4:2:2 a 10 bit non ricevono automaticamente lo stesso identificatore. Dolby Vision profilo 5 è un Main10 regolare, ma gli altri decoder non sanno che cosa significano i suoi colori. |
| AV1 e VP9 | Verifica 4:2:0 fino a 10 bit | La scelta non richiede il medesimo filtro usato per H.264 o HEVC. |
| MPEG-1, MPEG-2 video e VP8 | Verifica 4:2:0 fino a 8 bit | Un flusso MPEG-2 4:2:2 è distinto dal riferimento ordinario. |
| AAC | Al massimo sei canali e 48 kHz, profili LC e HE, disposizione dei canali fra quelle numerate | Il decoder di Windows accetta anche il resto, per poi fallire o restare muto: succede con il 5.1 che FFmpeg ricava dal Dolby Digital. La decisione è in `IsCommonAac` e `IsUnusualAac`, non in `CanOthersDecode`. |
| Altri codec video riconosciuti | La selezione speciale non li affida al percorso comune | La sorgente sceglie l’identificatore privato. Una voce non riconosciuta non diventa decodificabile per questo motivo. |

Se il descrittore pixel non è disponibile, `Is420` lascia passare il controllo sul formato: non è una misura positiva della crominanza. Il requisito di conversione, dove previsto, rimane distinto. Per i casi che non soddisfano il criterio la funzione `VideoSubtype` usa l’ultimo sottotipo della voce. La costruzione della tabella aggiunge l’identificatore privato dopo quelli con nomi di contenitore. Una modifica all’ordine richiede quindi il riesame dei consumatori e dei test.

Il caso `MediaSource.KeepsWhatOthersCannotDecode` confronta le coppie di ingressi selezionando esplicitamente la sorgente interna. Questo prova il contratto voluto dal codice, non che tutte le applicazioni Windows scelgano quella sorgente.

Percorso nei sorgenti: [Demuxer](source/demuxer.cpp)  ·  [Tipo della traccia](source/stream_type.cpp)  ·  [Elenco dei sottotipi](codecs/codec_table.cpp)  ·  [Casi di regressione](../tests/source_test.cpp)

<a id="sezione-03"></a>

## Video indicizzato: perché un byte non è sempre luminanza

Nel [contratto della palette](codecs/palette.h) una tavola completa ha 256 voci nel formato `0xAARRGGBB`. Una tavola assente lascia un vettore vuoto. I pixel indicizzati selezionano un colore: interpretarli sempre come livelli di grigio altera la resa anche quando numero e posizione dei campioni sono corretti.

1. [ReadColors](codecs/stream_format.cpp) cerca la descrizione del campione QuickTime e, se necessario, recupera la profondità dall’attributo fornito dal lettore AVI. Se manca ancora la tavola e la profondità è al massimo 8 bit, consulta `MF_MT_PALETTE` e poi `MF_MT_USER_DATA`. Quando cambiano solo i colori, `ContinueStream` aggiorna la tavola senza attendere un nuovo fotogramma chiave.
2. [Il lettore di colori](codecs/palette.cpp) tratta le profondità indicizzate di 1, 2, 4 e 8 bit. In QuickTime separa il flag di grigio dalla profondità utile; distingue una tabella esplicita, una scala di grigi e i colori Macintosh. La modalità grigia di Cinepak è un caso separato. La tavola completata viene portata a 256 voci opache.
3. [PacketReader](codecs/packet_reader.cpp) allega i dati di palette al pacchetto quando il formato ne porta una. In fase di prova separare presenza dell’attributo, interpretazione della profondità, selezione del colore e conversione del frame finale.
4. Dalla sorgente interna i colori nuovi, le intestazioni nuove e il segno delle immagini da non mostrare viaggiano in due attributi del campione, `SAMPLE_SIDE_DATA` e `SAMPLE_IS_HIDDEN`: un campione di Media Foundation non ha altro posto. Dopo un salto [Demuxer](source/demuxer.cpp) ripete la palette in vigore, perché il decoder può essere nuovo.

### Preferenze e disponibilità non sono sinonimi

Il rilevamento lavora sui sottotipi, non solo sul nome del codec. `SubtypesToAdd` considera sia le limitazioni note sia la disponibilità di un’altra trasformazione funzionante. `SubtypesToApprove` esclude le voci già coperte da un componente Store funzionante. La registrazione delle preferenze per l’utente esclude anche i sottotipi privati, i nomi con due significati e i codec per i quali il decoder di Windows resta la prima scelta, conservando le scelte di terzi già presenti. Le eccezioni sono Opus, il cui decoder di sistema conosce solo mono e stereo, MPEG-4, il cui decoder lascia nere molte immagini codificate da FFmpeg con B-frame, e H.263, il cui decoder accetta l’H.263+ senza mai mostrarne un’immagine. La colonna `Rank` della tabella esprime questa scelta: `Substitute` lascia il campo a Windows, `Reserve` subentra per i flussi che rifiuta, `First` precede. FLAC è del primo tipo per un motivo preciso: nella versione 0.1.0 i lettori preferivano il decoder di LibreCodec, che consegna campioni in virgola mobile, ma il lettore FLAC di Windows non gli passava fotogrammi interi e il suono si interrompeva. Registrare un decoder dove Windows basta a sé stesso non è mai innocuo. Un formato decodificabile direttamente dalla sorgente interna non è perciò necessariamente il primo per tutte le applicazioni.

<a id="sezione-04"></a>

## Negoziazione video e disponibilità effettiva del dispositivo

1. `OpenDevice` ottiene il servizio Direct3D dal gestore DXGI. `TextureFormatsOf` tenta la creazione reale di texture 64 × 64; la sola risposta di `CheckFormatSupport` non basta. I candidati comprendono NV12, P010, YUY2, Y210 e formati RGB.
2. L’assenza di NV12 rende il dispositivo inadatto a questo percorso. La proposta di device manager può essere rifiutata con `MF_E_UNSUPPORTED_D3D_TYPE`: il chiamante deve considerare il percorso di sistema. Non è una prova che il file compresso sia danneggiato. Il decoder dichiara anche `MF_SA_D3D_AWARE`, perché Firefox guarda solo quello prima di offrire il suo dispositivo Direct3D 11; ai vecchi programmi che intendono davvero Direct3D 9 risponde con lo stesso rifiuto.
3. `OutputFormatsFor` ordina i candidati in funzione del formato decodificato. Per profondità superiori a 8 bit dà priorità a P010; Y210 conserva la crominanza 4:2:2 dove previsto. Per 4:2:0 a profondità elevata Y210 non è la seconda scelta. Per NV12 da video progressivo a 10 o 12 bit, [chroma.cpp](transforms/chroma.cpp) applica il dithering del convertitore di riferimento: sul 4:2:0 planare unisce le componenti senza ricampionare, sul 4:2:2 compatibile usa il filtro bicubico verticale. La media di due righe arrotondata per eccesso resta per le conversioni dirette da 4:2:2 che conservano la profondità. `TextureConverter` sulla scheda grafica può arrotondare diversamente. L’elenco viene ristretto ai formati di texture effettivamente disponibili quando si usa il dispositivo. Se di un filmato HEVC nessuno ha detto nulla, come succede solo con i browser, P010 si aggiunge dopo la prima immagine: Firefox rinuncia se lo trova prima. Nelle versioni di Windows precedenti alla build 26100 `FormatsFor` mette davanti i formati a 8 bit per i filmati con i colori della televisione prima dell’HD: lì `MediaPlayer` fallisce con P010 finché nessuno gli ha dato un posto per le immagini.
4. `FrameWriter` configura il layout con il tipo selezionato. In NV12 e P010 il piano di crominanza interlacciata UV segue la luminanza, con lo stesso passo di riga. Nei formati planari 4:2:0 il passo della crominanza è dimezzato; YV12 scambia l’ordine fisico dei piani rispetto alle alternative I420/IYUV. Non confondere campi video interlacciati con l’alternanza dei componenti UV.
5. Le dimensioni visibili possono essere minori di quelle codificate. `VideoDecoder::Crop` riduce il fotogramma alla parte da mostrare, chiesta dal flusso o dal contenitore, nello stesso modo su processore e GPU. Al decoder vanno comunicate le dimensioni codificate, perché alcuni le confrontano con quelle scritte nei fotogrammi.
6. Per i filmati più grandi di 1920 × 1088 in numero di pixel, se il dispositivo del lettore rifiuta il 4:2:2 oppure HEVC Main 12 in 4:2:0, il decoder può provare un’altra scheda. Per Main 12 occorre il supporto a P016, non solo l’annuncio del profilo. Prima della conversione, `PlanarMain12` separa U e V senza perdere nessuno dei dodici bit significativi. Non si cerca una seconda scheda per le miniature.
7. Su CPU la selezione automatica dei thread tiene conto delle dimensioni e del codec: al massimo quattro per CineForm, che usa grandi aree di lavoro, e dodici per JPEG 2000 oltre 1920 × 1088, per lasciare qualcosa alla conversione delle immagini (sei nei programmi a 32 bit, che hanno poco spazio di indirizzamento). La scelta esplicita dell’applicazione rimane prioritaria.
8. Per una regressione separare perdita del dispositivo, sottotipo non più disponibile, variazione della risoluzione e semplice discontinuità temporale. Confrontare contatori di immagini, tempi, provenienza della superficie e contenuto visibile prima di giudicare la qualità della conversione.

### Copie e bordi: cosa verificano le prove di FrameWriter

Quando il buffer di destinazione richiede dimensioni pari, la conversione può replicare l’ultima colonna o riga della parte visibile. Il riempimento non autorizza letture dopo l’ultimo pixel della sorgente. I passi di riga possono avere segno e allineamento diversi: una bitmap memorizzata dal basso non equivale a una rotazione della scena.

`ReadsNothingBeyondThePicture` copre rappresentazioni planari, impacchettate, in scala di grigi e RGB anche invertite. `CopiesWithoutLoss` distingue copie in layout equivalenti da conversioni di colore: include I420, NV12, P010, YUY2, Y210 e ARGB32. Il percorso P010 colloca i dieci bit significativi in alto nella parola, diversamente dalla rappresentazione planare a dieci bit del backend. Non confondere tale riallineamento con una modifica della gamma o della matrice cromatica.

### Salti da un punto all’altro

`Demuxer::Seek` non dà per buona la posizione trovata da FFmpeg: legge avanti finché incontra un fotogramma chiave precedente all’istante richiesto e, se non c’è, riprova più indietro. Nei formati senza indice, o quando si torna vicino all’inizio, riapre il contenitore e scarta ciò che precede. `MediaSource.JumpsToTheBeginningAndToTheEnd` confronta i primi campioni dopo un salto con quelli dell’apertura in ogni tipo di contenitore. Pochi decoder di FFmpeg conservano dati dopo `avcodec_flush_buffers`: `RemembersAfterFlush` li elenca, e vengono riaperti.

### Registrazioni incomplete e nomi sbagliati

Non tutti i ricevitori scrivono tutto. La sorgente di Windows cerca dieci pacchetti consecutivi da 188 o 192 byte, o un’intestazione di DVD, soltanto nei primi 4 KiB; rifiuta le trasmissioni senza le tabelle dei programmi e non riproduce nulla di quelle senza orologio. `IsUnusualBroadcast`, `ReadAnnouncements` e `HasClock` riconoscono questi casi e il gestore di soccorso se ne fa carico.

Windows rifiuta anche i file con l’estensione sbagliata, ma solo se il programma chiede unicamente a chi è responsabile di quel nome. Lo dice un indicatore di `BeginCreateObject`: quando è presente, come nel lettore di Windows 11, Windows trova da sé la sorgente giusta e il soccorso non interviene; altrimenti `FitsName` confronta nome e contenuto.

### Tempi che ricominciano

Trasmissioni e DVD contengono un orologio a 33 bit, che riparte da zero ogni 26 ore e mezza e cambia ora dove nel file comincia un’altra registrazione: per una giunzione con `copy /b`, per più filmati nello stesso `.vob`, per un’emittente che cambia studio. Quando torna indietro, la sorgente di Windows perde le immagini successive; per questo il gestore di soccorso si fa carico di quei file.

[timeline.cpp](source/timeline.cpp) legge l’orologio in una decina o ventina di punti, più fitti verso i due estremi, e approfondisce gli intervalli in cui il tempo diminuisce o è troppo poco per i dati che contengono. `ClockStartsOver` si ferma al primo indizio certo e serve al soccorso; `Timeline` individua tutti i punti e dà al demultiplexer la durata complessiva e la posizione nel file di ogni istante. I vuoti di più di cinque minuti vengono tolti.

Durante la lettura `Demuxer::ContinueTimes` prosegue i tempi da dove era arrivata la parte precedente: il primo flusso che riparte continua senza pausa e gli altri, sottotitoli compresi, ricevono lo stesso spostamento, altrimenti audio e immagini perderebbero il sincrono. Un solo tempo fuori posto è un pacchetto danneggiato e non sposta nulla, nemmeno se è il primo: flussi che stanno insieme sono vicini anche nel file, quindi uno che dichiara ore di distanza viene riportato accanto agli altri. Molte immagini hanno due tempi, quello di decodifica e quello in cui mostrarle: se distano più di cinque secondi, uno è danneggiato e resta solo quello che concorda con gli altri, altrimenti il lettore si fermerebbe ad aspettare l’immagine per ore. `Demuxer::ForgetTime` toglie invece il tempo alle immagini MPEG-2 che dopo un salto non si possono decodificare, perché il decoder di Windows lo darebbe a un’altra. Le prove di [timeline_test](../tests/timeline_test.cpp) spostano l’orologio in decine di punti diversi e confrontano ogni salto con la lettura continua.

Alcuni ricevitori iniziano la registrazione con pochi pacchetti rimasti in memoria da prima: Windows crede allora che duri un giorno intero. `FindBeginning` li riconosce e `InputStream::StartAt` li toglie, così FFmpeg non li vede nemmeno.

Se le registrazioni unite provengono da canali diversi, i flussi hanno numeri diversi e si riproduce solo la prima, come in Windows. Di una registrazione con più programmi si riproduce soltanto il primo, perché ognuno ha un orologio proprio.

### Matrice e colori primari

I lettori di Windows non leggono la matrice con cui sono stati prodotti i colori: la deducono dai colori primari e, se mancano, dalle dimensioni dell’immagine. [WriteColor](codecs/color.cpp) dichiara perciò i primari della stessa famiglia della matrice, salvo che il filmato ne abbia di più ampi.

### Tempi delle immagini

Un file AVI non dice quando mostrare le immagini: la sorgente di Windows consegna l’istante in cui vanno decodificate, che con i B-frame è un altro. [PictureTimes](codecs/picture_times.cpp) se ne accorge perché quei tempi non tornano mai indietro, e li riassegna nell’ordine di uscita dal decoder. `PictureTimes.SurviveLostPictures` verifica che un pacchetto perso non sposti tutto ciò che segue. Dove la sorgente conosce i tempi giusti nulla cambia.

L’AV2 mostra metà delle immagini senza che il file dica quando: il decoder lo ricava dal loro numero, come spiega la [guida all’architettura](../docs/architecture.md). In un flusso senza contenitore mancano anche gli altri tempi; la sorgente lo dichiara con `MT_HAS_DECODING_TIMES`, e `PictureTimes` li assegna nell’ordine in cui le immagini escono.

### Sottotitoli

[SubtitleConverter](subtitles/subtitle_converter.cpp) riconduce ogni traccia a SRT, ASS, immagini di Blu-ray o immagini di DVD, le quattro forme che Windows sa mostrare. Il testo degli MP4 e il WebVTT diventano SRT con grassetto, corsivo e sottolineato; il televideo diventa ASS; le immagini DVB, e quelle dei DVD quando il file non ne indica i colori, passano per il decoder di FFmpeg e diventano [immagini di Blu-ray](subtitles/disc_pictures.cpp). [SubtitleFeed](subtitles/subtitle_feed.cpp) le passa a Windows tramite `MediaStreamSource`, disponibile per questo scopo da Windows 10 versione 2004. Se Windows non accetta una traccia restano le altre.

**Televideo.** [TeletextPage](subtitles/teletext.cpp) legge una pagina secondo EN 300 706: conta solo il testo nei riquadri, che è l’unico visibile sopra le immagini. Colori e righe si conservano; `TeletextConverter` deduce l’allineamento da ciò che le righe hanno in comune. Molte emittenti annunciano soltanto la pagina iniziale, per esempio Rai 3 per la 777: [SearchTeletext](subtitles/subtitle_search.cpp) cerca in dodici punti del file le pagine che si dichiarano di sottotitoli e il cui testo cambia. Arabo ed ebraico non sono coperti.

**DVD.** Lingue e colori stanno nei file `.ifo`, non nel `.vob`. Le tracce prendono quindi un numero e `GuessColors` ricava i colori dalla forma: ciò che tocca la parte trasparente è il bordo e diventa nero, l’interno diventa bianco. Le posizioni valgono per uno schermo di 720×576 o 720×480 punti, qualunque sia la risoluzione del filmato. `SearchDvdSubtitles` trova i flussi anche se il primo sottotitolo arriva dopo minuti.

**Durata.** Windows deve conoscere la fine di un sottotitolo prima che appaia, ma televideo, DVB e Blu-ray dicono solo che cosa si vede da un certo istante. `Demuxer::Read` trattiene quelli che qualcuno sta guardando finché non ne trova la fine, e divide in parti di cinque secondi quelli che restano a lungo; `Demuxer::ReadAhead` legge in anticipo quando la sorgente non ha altro da fare. Dopo un salto `Demuxer::FindEarlierSubtitles` recupera dall’indice Matroska il sottotitolo che dovrebbe già essere sullo schermo.

Nelle immagini dei Blu-ray Windows scambia rosso e blu e usa sempre la matrice del video SD: `DiscPictures` corregge i colori perché risultino giusti dopo questi errori. Del testo contano le impostazioni dell’utente in *Accessibilità > Sottotitoli*: se è stato scelto uno stile, i colori del televideo non si vedono.

### Dolby Vision

Le immagini del profilo 5, e del profilo 10.0 con AV1, usano uno spazio colore proprio: senza le istruzioni che le accompagnano appaiono viola e verdi. [ReadDolbyVision](codecs/dolby_vision.cpp) traduce in curve e matrici ciò che FFmpeg legge dal flusso. [DolbyVisionConverter](transforms/dolby_vision_converter.cpp) le applica con lo [shader](transforms/dolby_vision.hlsl) in tre passaggi, oppure con il [processore](transforms/dolby_vision_cpu.cpp) se le immagini sono in memoria o la scheda grafica non è adatta. L’uscita è HDR10 e viene annunciata come tale. Una modifica a uno dei due percorsi va riportata nell’altro: `DolbyVision.LooksTheSameOnGpuAndCpu` li confronta con ogni posizione della crominanza. I comandi grafici vengono registrati a parte, perché il dispositivo appartiene al programma che mostra il video e il suo stato non deve cambiare: lo verifica `DolbyVision.LeavesTheStateOfTheDeviceAlone`. Le istruzioni per adattare ogni scena a uno schermo meno luminoso non vengono usate.

### Tempi dell’audio

I lettori WAV e AVI di Windows calcolano i tempi dei campioni da una velocità media che spesso è imprecisa. `PacketReader` usa il primo e poi conta i campioni, finché non manca qualcosa. Riconosce questi flussi dall’assenza degli attributi che le altre sorgenti impostano, elencati in `HasCalculatedTimes`.

<a id="sezione-05"></a>

## Immagine fissa, miniature e trasparenza

La [struttura del file HEIF](image/heif_file.cpp) è letta separatamente da ciò che se ne fa: elementi, proprietà, riferimenti e posizione dei dati, anche in più pezzi. Il [lettore HEIF](image/heif_reader.cpp) ne ricava l’immagine da mostrare: ricompone le tessere, sovrappone o riprende altre immagini, poi ritaglia, ruota e specchia nell’ordine scritto nel file. Il bordo codificato può avere riempimento. La [conversione delle immagini](image/picture.cpp) distingue dimensione memorizzata e orientamento finale, tratta l’opacità separata come piano in scala di grigi e distingue immagini ferme e video quando mancano le indicazioni di intervallo. L’adattamento di gamma estesa per lo schermo non equivale a cambiare i pixel del file originale.

| Sintomo | Dove guardare |
| --- | --- |
| Una striscia estranea lungo il bordo | Il ritaglio `clap`, applicato da `View::Cut`: conta la posizione fra le altre istruzioni. |
| Contrasto ridotto in bianco e nero, anche nei film | `WithGreyChroma` in [ffmpeg.cpp](common/ffmpeg.cpp): swscale tratta sempre i grigi come intervallo completo. |
| Colori diversi fra la miniatura e la foto | La conversione del profilo in sRGB nel [provider delle miniature](image/thumbnail_provider.cpp), oppure l’anteprima incorporata scelta da `FindPreview`. |
| Colori diversi fra Foto e la miniatura | L’estensione HEIF di Microsoft, che in NV12 usa la matrice BT.709 dove il file dice BT.601. `VideoTransform::FormatsFor` le offre per questo P010, ma solo se la foto dichiara tutti i suoi colori. |

### Gli altri formati di immagine

La [tabella dei formati](image/picture_formats.cpp) dice per ognuno estensioni, primi byte e codec: da lì vengono riconoscimento, registrazione e voci di Explorer. Il lettore giusto lo sceglie [open_picture.cpp](image/open_picture.cpp), separato perché `lcctl` usa la stessa tabella e non deve portarsi dentro i decoder. Il Targa non ha una firma e si riconosce da valori plausibili dell’intestazione. Tutti i lettori realizzano [PictureReader](image/picture_reader.h).

| Lettore | Che cosa decide |
| --- | --- |
| [CodecPictureReader](image/codec_picture_reader.cpp) | JPEG 2000, OpenEXR, Radiance HDR, Targa, QOI, PCX, Netpbm, DPX, SGI, Sun raster: il file intero è un pacchetto per FFmpeg. Per le sole dimensioni bastano di solito i primi 256 KiB. Nei Targa l’ultimo canale conta soltanto se è dichiarato e usato. |
| [RenderLight](image/light.cpp) | Porta la luce lineare su uno schermo. Fino a metà del bianco non cambia nulla; il resto si comprime quanto serve alle parti più luminose. L’esposizione si corregge solo se altrimenti non si vedrebbe niente, guardando sempre gli stessi punti perché miniatura e immagine coincidano. |
| [FindExrPicture](image/exr_header.cpp) | Fra parti e livelli di un OpenEXR sceglie l’immagine finita (`Combined` in Blender) e legge i colori primari. |
| [PsdReader](image/psd_reader.cpp) | Legge solo l’immagine composta, e per una miniatura una parte delle righe. Toglie la carta bianca su cui Photoshop posa ciò che è trasparente; inchiostri, Lab e grigi con profilo passano da Little CMS. Se l’immagine composta manca, la miniatura viene dall’anteprima. |
| [JxlReader](image/jxl_reader.cpp) | JPEG XL con libjxl. Se i valori sono quelli originali restano com’erano, con il loro profilo; altrimenti si chiedono i colori di uno schermo con gli stessi primari. |
| [RawPhotoReader](image/raw_photo_reader.cpp) | Foto RAW: mostra la foto finita che la fotocamera ha messo nel file, e per una miniatura ne prende una più piccola se c’è. Se è molto più piccola del sensore sviluppa i dati di quello, ma torna alla foto della fotocamera quando il risultato non le somiglia o c’era pochissima luce. La trova [RawPhotoFile](image/raw_photo_file.cpp) nelle [cartelle TIFF](image/tiff_file.cpp), nei film a un’immagine sola di Canon o cercando ovunque non ci siano dati del sensore; da lì vengono anche verso, colori e dati di scatto. Un TIFF qualunque viene rifiutato. WIC chiede prima a noi: [ImageDecoder](image/image_decoder.cpp) si tira indietro se Windows mostra almeno quattro pixel su cinque. |
| [Negative](image/negative.cpp) | Sviluppa un DNG quando la foto finita manca, è minuscola o ha un quarto dei pixel. [ReadRawTile](image/raw_tile.cpp) legge i riquadri: senza compressione, JPEG senza perdite, JPEG XL e il [VC-5](image/vc5.cpp) delle GoPro. Poi mosaico, bilanciamento, matrici della fotocamera, mappe di luminosità e curva, nell’ordine della specifica. Il colore che manca a ogni pixel si cerca lungo i bordi, non attraverso. |
| [SensorPhoto](image/sensor_photo.cpp) | I dati del sensore in tutti gli altri formati, letti da LibRaw: solo i numeri, da nero a bianco, e il bianco di quel momento. Dei sensori insoliti, come i primi di Fujifilm, LibRaw ricostruisce anche i colori. |
| [FindLook](image/camera_look.cpp) | Confronta la piccola foto finita con i dati del sensore e ne ricava curva, colori, bianco, distorsione e bordi scuri. `IsConvincing` dice se le due si somigliano; il confronto considera che ciò che satura il sensore diventa bianco. La curva non ha gradini, che in un cielo si vedrebbero. |
| [ReduceNoise](image/noise.cpp) | Misura la grana dove la foto è più liscia e la toglie, soprattutto quella colorata. Le foto senza grana restano come sono. |
| [SvgReader](image/svg_reader.cpp) | Disegni SVG con LunaSVG, larghi o alti almeno 1024 punti. Scompatta gli `.svgz` e scrive per esteso le abbreviazioni di Illustrator. Le correzioni nel [suo port](../ports/lunasvg/untrusted-files.patch) impediscono di aprire altri file e limitano lavoro e memoria. |
| [OpenMetafile](office/metafile.cpp) | I disegni registrati da Windows (`.wmf`, `.emf`), che Windows stesso ridisegna. Ai WMF senza misure premette quelle dell’intestazione, e toglie ciò che valeva per un altro schermo. Se c’è anche il linguaggio di GDI+ usa quello, che ha i bordi morbidi. Li disegna su bianco e su nero: la differenza è l’opacità. |
| [IllustratorReader](image/illustrator_reader.cpp) | File `.ai`: sono PDF, e li disegna `Windows.Data.Pdf`, chiamato da un thread a parte perché chi chiede può averne uno con finestre. Dei PDF qualunque dà solo la miniatura della prima pagina. In un disegno salta le pagine vuote e mette uno sfondo scuro sotto ciò che è bianco. Se Windows non finisce più, dopo otto secondi si va avanti senza. |
| [XcfReader](image/xcf_reader.cpp) | GIMP non salva l’immagine finita: [XcfFile](image/xcf_file.cpp) legge livelli, gruppi e maschere, [Blend](image/blend.cpp) li sovrappone con i modi vecchi (numeri per lo schermo) e nuovi (luce). Lavora a fasce per non tenere tutto in memoria. |
| [OpenPainting](image/previews.cpp) | Krita e OpenRaster: [archivi](image/zip_file.cpp) con dentro un PNG dell’immagine finita. Se manca, vale l’anteprima più grande che c’è. |
| [OpenPreview](image/previews.cpp) | Solo per le miniature: trova l’immagine che quasi ogni programma mette nei propri file, dal disegno di AutoCAD al documento di Pages. Una tabella dice come comincia ogni tipo di file e chi sa dov’è l’immagine; la legge [EmbeddedPictureReader](image/embedded_picture_reader.cpp) con i decoder di Windows. Chi non ha immagini viene disegnato: i modelli da [ModelReader](image/model_reader.cpp), tutto ciò che è piatto da [DrawingReader](image/drawing.cpp). |
| [OpenWordFile](office/word_file.cpp), [OpenWorkbook](office/workbook.cpp), [OpenPresentation](office/slides.cpp), [OpenDiagram](office/diagram.cpp) | La prima pagina di Word, Excel, PowerPoint e Visio dal 2007: archivi di testi XML, che [Part](office/package.cpp) apre con i loro collegamenti. [OpenOldWordFile](office/old_word_file.cpp), [OpenOldWorkbook](office/old_workbook.cpp) e [OpenOldPresentation](office/old_slides.cpp) leggono quelli dal 1997, fatti di numeri, e [OpenRichText](office/rich_text.cpp) l’RTF. [OpenBinaryWorkbook](office/binary_workbook.cpp) legge gli `.xlsb`, che hanno i disegni degli `.xlsx` e le celle fatte di numeri. |
| [OpenOdfFile](office/odf_file.cpp) | La prima pagina di testi, tabelle, presentazioni e disegni di LibreOffice e OpenOffice. Ognuno può contenere gli altri: li disegna tutti [OdfPainter](office/odf_painter.h), i [testi](office/odf_text.cpp) e le [forme](office/odf_shapes.cpp), che si descrivono con formule. [OdfStyles](office/odf_styles.cpp) risale dagli stili a quelli su cui si basano, e [ReadOdfChart](office/odf_chart.cpp) legge i grafici. L’immagine già pronta nel documento vale solo se è recente e grande abbastanza. |
| [PrintedPage](office/page.cpp) | Il foglio su cui tutti disegnano, in punti: lettere, linee, superfici e immagini, che Direct2D ripete a qualunque grandezza. [Typesetter](office/letters.cpp) compone le righe e sostituisce i caratteri che mancano, [Flow](office/flow.cpp) mette in colonna paragrafi e tabelle attorno alle immagini, [DrawSheet](office/sheet.cpp) le celle, [DrawChart](office/chart.cpp) i grafici, [MakeNamedOutline](office/outlines.cpp) le forme che hanno un nome. |
| [OpenPrintedFile](office/printed_file.cpp) | XPS e DWFx: li disegna il componente di Windows per la stampa. |
| [OpenMail](office/mail.cpp) | Le e-mail (`.eml`) e gli elementi di Outlook (`.msg`): parti dentro parti, ognuna con la propria codifica ([encoded_text](common/encoded_text.cpp)). [ReadWebPage](office/web_page.cpp) trasforma l’HTML negli stessi paragrafi e nelle stesse tabelle di Word. Le immagini esterne non vengono mai chieste alla rete: al loro posto resta un riquadro. |
| [OpenInvoice](office/invoice.cpp) | Fatture elettroniche: FatturaPA, UBL e CII diventano la stessa struttura e lo stesso foglio, nella lingua del venditore. Il primo elemento deve dire che è una fattura: gli altri `.xml` restano come sono. |
| [OpenCard](office/cards.cpp) | Contatti (`.vcf`) e appuntamenti (`.ics`), da soli o in elenco. Persone, date e caratteri di queste pagine sono in [simple_page](office/simple_page.cpp). |
| [OpenMarkdown e OpenNotebook](office/markdown.cpp) | Testi in Markdown e quaderni di Jupyter: diventano HTML e poi le stesse pagine delle e-mail. Le immagini su un sito restano fuori. |
| [OpenMindMap](office/mind_map.cpp) | Mappe mentali di FreeMind e Freeplane, con i rami ai due lati, ed elenchi OPML. |
| [Canvas](diagrams/canvas.cpp) | Il foglio di chi disegna scatole e linee: cresce con ciò che contiene e non lascia sparire le linee sottili. Lo usano [diagrams.net](diagrams/graph_model.cpp), [Excalidraw](diagrams/whiteboard.cpp), [BPMN](diagrams/process_map.cpp), [yEd](diagrams/graphml_file.cpp) e le formule chimiche. |
| [Plan](electronics/plan.cpp) | Lo stesso per l’elettronica, in millimetri: [KiCad](electronics/kicad_file.cpp), [EAGLE](electronics/eagle_file.cpp) e [Gerber](electronics/gerber_file.cpp) riempiono un [Board](electronics/board.cpp) o un [Circuit](electronics/circuit.cpp). |
| [OpenMolecule](chemistry/molecule_file.cpp) | Molecole: [MakeModel](chemistry/molecule.cpp) fa sfere, legami e nastri e gira il lato più largo verso chi guarda, [DrawFormula](chemistry/formula.cpp) disegna quelle piane come sui libri. |
| [OpenDjvu](image/djvu_reader.cpp) | Libri scansionati: inchiostro nitido, colori sfocati e carta sono tre [strati](image/djvu_layers.cpp), scritti da due [codici aritmetici](image/djvu_bits.cpp). |
| [OpenSignedFile](common/signed_file.cpp) | Toglie le buste di firma (`.p7m`), anche una dentro l’altra. Lo chiama `CreateThumbnail` prima di tutto il resto, con il nome del file senza l’ultima estensione. Non dice se la firma è valida. |
| [ReadModel](image/model_file.cpp) | Riconosce i formati 3D e ne fa un elenco di triangoli: [STEP](image/step_file.cpp), [IGES](image/iges_file.cpp) (tradotto in STEP), [glTF](image/gltf_file.cpp), [FBX](image/fbx_file.cpp), [COLLADA](image/collada_file.cpp), [USD e USDZ](image/usd_file.cpp), [VRML e X3D](image/vrml_file.cpp), [3DS, OFF, AMF e VOX](image/simple_models.cpp), [IFC](image/ifc_file.cpp), [costruzioni](image/block_build.cpp) e [modelli](image/blockbench_file.cpp) di Minecraft. |
| [Solid](image/solid.cpp) | I corpi da cui se ne tagliano altri, come i muri con le finestre. Conoscono anche i blocchi convessi di cui sono fatti, così nel taglio si vede lo spessore. Li riempie [ShapeReader](image/ifc_shapes.cpp) per i modelli di edifici. |
| [SplatReader](image/splat_reader.cpp) | Le scansioni che sembrano foto da ogni lato (*Gaussian splats*), lette da [ReadSplats](image/splat_file.cpp) in sei formati. Ordina le macchie per distanza e le sovrappone, dopo una prova piccola che dice dove c’è qualcosa. |
| [ReadCloud](image/cloud_file.cpp) | Nuvole di punti: `.las`, `.pcd` e testi con una riga per punto. Senza colori, valgono le classi assegnate dai programmi: terreno, piante, edifici, acqua. |
| [OpenEmbroidery](image/embroidery_reader.cpp) | I ricami in 17 formati. Metà non dice che cos’è: decide il nome del file, che `CreateThumbnail` riceve da Esplora file. |
| [OpenToolPath](image/toolpath_reader.cpp) | Il G-code: con l’estrusione diventa un modello, senza un disegno visto dall’alto. |
| [OpenTrack](image/track_reader.cpp), [OpenPlot](image/plotter_reader.cpp), [OpenSprite](image/sprite_reader.cpp), [OpenWebFont](image/font_reader.cpp) | Percorsi GPS, HP-GL e lavori dei laser Ruida, Aseprite e caratteri WOFF. |
| [OpenAtlas](image/atlas_file.cpp) | Cartine di confini, strade e luoghi: GeoJSON, TopoJSON e shapefile. |
| [OpenBrushes](image/brush_file.cpp) | Pennelli, motivi e tavolozze di Photoshop, GIMP, Procreate e Krita; le [texture](image/texture_file.cpp) `.vtf`, `.blp` e `.paa`. |
| [OpenAppIcon](image/app_file.cpp) | L’icona di un’app Android: legge il manifesto e la tabella delle risorse nei loro formati binari, sceglie l’immagine per lo schermo più fine oppure sovrappone i livelli di un’icona adattiva. I disegni vettoriali diventano SVG. |
| [OpenIconOfPackage](image/package_icon.cpp) | L’icona delle app per iPhone, di quelle del Microsoft Store e dei pacchetti NuGet. I PNG di Apple hanno rosso e blu scambiati e sono senza somme di controllo: vengono prima rimessi a posto. |
| [OpenUnityPackage e OpenUnrealAsset](image/game_file.cpp) | Le piccole immagini che Unity e Unreal mettono accanto a ciò che esportano; di un pacchetto se ne vedono fino a quattro. |
| [OpenStage](image/scratch_file.cpp), [OpenMacIcon e OpenGameIcon](image/icon_file.cpp) | La scena di un gioco di Scratch 2 o 3, le icone del Mac e quelle dei giochi per Nintendo DS. [Collage](image/collage.cpp) sovrappone le immagini, girate e ingrandite. |
| [DicomReader](image/dicom_reader.cpp) | Immagini mediche: [DicomFile](image/dicom_file.cpp) legge gli elementi, il lettore applica scala, finestra e tavolozza e lascia a FFmpeg JPEG, JPEG 2000 e JPEG-LS. Di una serie mostra quella a metà. |
| [DdsReader](image/dds_reader.cpp) | Texture: blocchi BC1–BC7 con bcdec, numeri interi e in virgola mobile, tavolozze; i cubi si vedono aperti. Ignora l’opacità se non si vedrebbe niente. Nel registro finiscono solo i tipi che Windows non apre (`unknownToWindows`): il suo decoder fallisce se prima ne è stato interpellato un altro. |

[registration.cpp](setup/registration.cpp) dà un programma ai tipi che non ne hanno: alle immagini il Visualizzatore foto di Windows, che mostra tutto ciò che WIC decodifica, a filmati e musica il Lettore multimediale, che riproduce anche ciò che non dichiara. Un’associazione esistente non viene toccata e la rimozione ripristina ciò che c’era.

In caso di trasparenza persa distinguere [decoder WIC](image/image_decoder.cpp), [provider delle miniature](image/thumbnail_provider.cpp) e gestore effettivamente scelto dal sistema. I test su letture a blocchi, metadati, orientamento e miniature verificano contratti differenti: un’anteprima corretta non esclude un problema in lettura completa. I [casi costruiti a mano](../tests/heif_test.cpp) coprono ciò che i telefoni non scrivono.

<a id="sezione-06"></a>

## Integrare una nuova voce senza rompere quelle esistenti

Controllare nell’ordine la [selezione di FFmpeg](../ports/ffmpeg-decoders/components.cmake), gli identificatori di formato, la [mappa dei contenitori](setup/containers.cpp) e le [regole di disponibilità](setup/support.cpp). La [registrazione](setup/registration.cpp) per la macchina e gli elenchi dell’utente hanno ambiti distinti. Per un flusso che Windows non decodifica nei propri contenitori valutare anche gli elenchi del [soccorso](source/rescue.cpp). Aggiungere una fixture sintetica e una prova mirata al confine interessato. Lo stesso video in contenitori differenti serve a isolare la lettura; due profili nello stesso contenitore isolano invece la scelta della trasformazione.

Per la regressione consultare [la suite](../tests/README.md) e la [matrice delle fixture](../tests/media/README.md). Queste sono evidenze da lettura statica, non risultati di esecuzione.
