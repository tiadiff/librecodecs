# LibreCodec · controllo, installazione e distribuzione

[← LibreCodec · architettura e integrazione Windows](../docs/README.md)

Percorso dall’utility lcctl agli artefatti di release. Distingue la diagnosi in lettura dalle operazioni che cambiano lo stato del sistema e dalla verifica del pacchetto completo.

*In English: [Installation](../README.md#installation) · [Contributing](../CONTRIBUTING.md)*

**In questa pagina**  
[Lettura dello stato e modifiche al sistema](#sezione-01) · [Ambiti della registrazione](#sezione-02) · [Dalla sorgente ai binari](#sezione-03) · [CI, confezionamento e rilascio](#sezione-04)

[Avviatore](install.cmd)  ·  [Pacchetti](package.ps1)  ·  [Criteri di contribuzione](../CONTRIBUTING.md)

<a id="sezione-01"></a>

## Lettura dello stato e modifiche al sistema

Il programma di controllo condivide con la DLL `lc_core`, ma non i decoder: da lì prende solo le tabelle e la registrazione, e una prova controlla che resti piccolo. Il dispatcher analizza i comandi, inizializza Media Foundation e distingue errori di sintassi e di esecuzione. Lo stato di un codec in elenco non dimostra che una specifica applicazione passi da quella trasformazione.

| Azione | Cosa si osserva | Confine della prova |
| --- | --- | --- |
| `version` | Versioni di LibreCodec e del backend FFmpeg | Identifica la build chiamata, non la DLL caricata da un altro processo. |
| `status` e `status --all` | Disponibilità dei formati e fornitori rilevati | La rilevazione considera la creazione del componente. Un inoltro S/PDIF non equivale a un decoder PCM. |
| `probe` su un campione noto | Richiesta di uscita non compressa al lettore di Windows, tempi di decodifica e durata complessiva del suono ottenuto | Confrontare lo stesso input con e senza `--cpu`. Il confronto non identifica da solo il collo di bottiglia. Un suono più corto del file segnala dati persi. |
| `probe --p010` | Richiede solo P010 per il video; può essere abbinato a `--cpu` e `--details`. | La profondità dell’uscita non dimostra la profondità originale. Il lettore può inserire un convertitore. |
| `probe --details` su un video | Lavoro CPU per fotogramma, numero di fotogrammi per tipo di memoria e attività dei motori video del processo | Il confronto dei contatori prima e dopo ogni traccia esclude gli altri programmi. Non attribuisce ogni singolo fotogramma a un decoder, né misura il rendering. |
| `probe` su un’immagine | Decoder scelto da WIC, dimensioni e tempo di decodifica | Foto e il Visualizzatore usano lo stesso percorso; un programma con lettori propri no. |
| `install` o `uninstall` | Cambiamento persistente dello stato di registrazione | Non sono comandi diagnostici. Distinguere installazione per utente e per macchina. |
| `update --check` | Versione installata e ultima versione stabile su GitHub | Legge soltanto. Senza `--check` installa la versione nuova; `--automatic on` e `--automatic off` cambiano l’attività pianificata. |

Il lettore di `probe` riporta la risorsa all’inizio fra stream successivi. Senza il riposizionamento, la lettura di una seconda traccia potrebbe iniziare a metà del contenuto o attendere il prossimo fotogramma chiave. Contare soltanto l’area visibile quando i buffer includono margini di allineamento.

[Dispatcher](lcctl/main.cpp)  ·  [Stato](lcctl/status.cpp)  ·  [Prova di lettura](lcctl/probe.cpp)  ·  [Gestione utente e macchina](lcctl/install.cpp)  ·  [Aggiornamento](lcctl/update.cpp)  ·  [Attività pianificate](lcctl/schedule.cpp)  ·  [App dello Store](lcctl/store_apps.cpp)

<a id="sezione-02"></a>

## Ambiti della registrazione

Dalla versione 0.13.0 il nome in *Impostazioni > App* è **HEVC, HEIC, & More LibreCodec**. La cartella, la chiave di disinstallazione e i nomi dei componenti registrati mantengono `LibreCodecs` per aggiornare le installazioni esistenti senza duplicarle.

- L’installazione per l’utente corrente e quella per tutti gli utenti hanno cartelle e autorizzazioni distinte. Il percorso `--in-place` è previsto solo per l’utente corrente. L’opzione globale è incompatibile con l’uso diretto di una cartella di sviluppo modificabile.
- In presenza di un’installazione di macchina, la richiesta locale completa le operazioni individuali sulla copia già registrata. Gli elenchi dei componenti approvati, di cui hanno bisogno le app dello Store e il soccorso dei file di Windows, restano associati all’utente. Non confondere la disponibilità nel desktop con quella in un’app isolata. Per gli altri utenti lo fa un’attività pianificata al loro prossimo accesso.
- Un’installazione di macchina si aggiorna da sola: un’altra attività pianificata avvia una volta al giorno `lcctl update --scheduled` con i diritti di Windows. Come funziona, di che cosa ci si fida e quali nomi non possono più cambiare è descritto nell’[architettura](../docs/architecture.md#updates). Con `--no-updates` l’installazione lascia l’attività spenta; chi l’ha spenta la ritrova spenta dopo ogni nuova versione.
- Il programma di controllo non sostituisce i gestori di sistema: per MP4, QuickTime, Matroska, MPEG, AAC e FLAC quello di LibreCodec viene interpellato prima, ma accetta solo i file che Windows non riprodurrebbe. Le app dello Store caricano decodificatori e sorgente soltanto da un’installazione per tutti gli utenti. L’esito delle immagini HEIF dipende anche dal gestore già scelto da Windows.
- Explorer affida le miniature a un processo separato, che tiene caricata la DLL finché una cartella resta aperta; un altro, avviato da LibreCodec, legge le proprietà dei file. Installazione e rimozione li chiudono, così la versione nuova vale subito; quando servono ripartono da soli.
- Il Lettore multimediale viene offerto per i tipi senza un programma solo all’utente che esegue `lcctl install`: il nome dell’app nel registro è suo. Le voci aggiunte portano il testo `LibreCodecs`, e la rimozione toglie solo quelle.
- L’avviatore del pacchetto verifica che la DLL sia stata estratta al suo fianco, annuncia che cosa cambierà e come tornare indietro, richiede un’installazione per tutti gli utenti e attende un tasto. Il test di installazione è una prova invasiva da riservare a un ambiente predisposto, non al computer di uso quotidiano.

<a id="sezione-03"></a>

## Dalla sorgente ai binari

```mermaid
flowchart TD
V["Manifesto e baseline"] --> B["Toolchain x64 / x86"]
B --> C["CMake + Ninja"] --> T["CTest se richiesto"]
T --> D["dist rigenerata"]
D --> P["Pacchetto, simboli, sorgenti e note"]
P --> I["Prova su archivio estratto"]
I --> R["Pubblicazione riservata ai tag"]
```

Lo [script di build](../build.ps1) richiede un percorso senza spazi, Git e Visual Studio 2022 o successivo con il carico di lavoro C++. Legge la baseline dalla [configurazione vcpkg](../vcpkg-configuration.json), prepara le dipendenze e isola il prompt degli strumenti per ciascuna architettura. Per impostazione predefinita prepara x64 e poi x86 con toolchain incrociata. `-Test` aggiunge CTest. `-SkipX86` cambia il perimetro: lo script di confezionamento completo si aspetta anche i simboli della DLL a 32 bit.

La directory `dist` viene ricreata dalla build, non è una seconda sorgente. La composizione prevista per una build completa comprende il programma x64, la DLL x64, quella x86 nella sottodirectory dedicata, l’avviatore, la licenza e le note sulle dipendenze. Non conservare modifiche manuali nei percorsi generati. Il progetto li esclude dal versionamento.

> [!WARNING]
> **Non pubblicare la copia locale come release.** Una cartella `dist` può risalire a una build precedente ai sorgenti, o essere incompleta se è stata usata `-SkipX86`. Ricostruire il pacchetto dai sorgenti e verificarne il contenuto prima di distribuirlo.

<a id="sezione-04"></a>

## CI, confezionamento e rilascio

| Passaggio | Invariante da controllare |
| --- | --- |
| [Integrazione continua](../.github/workflows/ci.yml) | Su main, richieste di integrazione o esecuzione manuale: matrice Windows 2022/2025, dipendenze in cache, build con test, prova di installazione da dist. La formattazione è un job Linux separato. |
| [Workflow release](../.github/workflows/release.yml) | Build su Windows 2025 senza la cache condivisa della CI. Per un tag, verificare la corrispondenza con il manifesto e la sezione del registro modifiche. La condizione del job publish è sul tipo di riferimento: per un collaudo manuale senza pubblicare scegliere un branch, non un tag. |
| [Preparazione degli artefatti](package.ps1) | Ricrea le directory di uscita e dei simboli, comprime il contenuto di dist, separa i PDB, cerca il sorgente FFmpeg scaricato dalla build, nella versione scritta nella ricetta, ed estrae le note della versione. La confezione non ricompila e non completa una dist parziale. |
| [Prova da archivio](../tests/installation.ps1) | Il workflow di release estrae il pacchetto applicativo, non i simboli. Il test controlla installazione, voce di rimozione, lettura di quattordici campioni, riproduzione con le regole delle app Store, disinstallazione e residui noti. |
| [Prova degli aggiornamenti](../tests/updates.ps1) | Installa il pacchetto e lascia che l’Utilità di pianificazione lo aggiorni: da un server locale con una versione più nuova, con un archivio danneggiato e con una release incompleta, poi dalla release vera di GitHub. Controlla anche che chi spegne gli aggiornamenti li ritrovi spenti e che alla fine non resti nulla. Invasiva come la prova da archivio. |
| [Controllo antivirus](../tests/defender.ps1) | Prima e dopo la prova da archivio Microsoft Defender, regolato per essere più sospettoso del solito e collegato ai server di Microsoft, esamina gli artefatti e il pacchetto estratto. Ciò che non accetta non viene pubblicato. Lo script cambia le impostazioni di Defender: usarlo solo su una macchina di compilazione. |
| Pubblicazione | Il job separato riceve i file prodotti, crea attestazioni per gli ZIP e allega alla release anche il sorgente FFmpeg. Un’attestazione di provenienza non equivale a una firma Authenticode dei singoli eseguibili. |
| [Scoop](../packaging/README.md) | Dopo la pubblicazione di un tag, [il workflow dei pacchetti](../.github/workflows/packages.yml) compila il modello del manifesto con la versione e l’impronta SHA-256 dell’archivio pubblicato, poi su Windows Server 2025 installa e rimuove LibreCodec con Scoop. Solo se la prova riesce, e solo per una versione senza trattino, aggiorna il bucket Scoop di questa repository. Non servono account né secret. Le richieste di integrazione che toccano `packaging/` o `bucket/` ripetono la prova con l’ultima release. |
| [Comando unico](../install.ps1) | `irm …/install.ps1 \| iex` chiede all’API di GitHub l’ultima release, confronta l’impronta SHA-256 dell’archivio con quella calcolata da GitHub (o con `SHA256SUMS.txt`), lo estrae in una cartella temporanea e avvia `lcctl install --all-users`. Gira in un blocco a sé: la sessione di chi lo esegue non cambia impostazioni e un errore non la chiude. Lo script arriva agli utenti appena è su main; il workflow dei pacchetti lo prova con l’ultima release a ogni tag e in ogni richiesta di integrazione che lo tocca. |

La versione di progetto è letta dal [manifesto](../vcpkg.json); il [registro delle versioni](../CHANGELOG.md) e le [note sulle dipendenze](../THIRD-PARTY-NOTICES.txt) fanno parte del controllo di distribuzione. La presenza del workflow non dimostra che una build sia stata eseguita o pubblicata.
