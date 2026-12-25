# LibreCodecs · suite di regressione multimediale

[← LibreCodecs · architettura e integrazione Windows](../docs/README.md)

La suite GoogleTest verifica separatamente il supporto dei formati, le trasformazioni, la sorgente di riproduzione, la resa delle immagini e la decodifica audio/video. Questa cartella non è un progetto CMake autonomo.

*In English: [Contributing](../CONTRIBUTING.md#tests)*

**In questa pagina**  
[Dal preset al processo di prova](#sezione-01) · [Che cosa copre ogni gruppo](#sezione-02) · [Campioni, riferimenti e riproducibilità](#sezione-03)

[Target di test](CMakeLists.txt)  ·  [Fixture](media)  ·  [Generatori multimediali](media/generate.ps1)  ·  [Immagini](media/generate_pictures.py)  ·  [Sottotitoli](media/generate_subtitles.py)  ·  [Dolby Vision](media/generate_dolby_vision.py)  ·  [Supporto](support/media.cpp)

<a id="sezione-01"></a>

## Dal preset al processo di prova

Configurare la radice con `LIBRECODECS_BUILD_TESTS` attivo. CMake abilita la funzionalità di manifest per GoogleTest, costruisce `lc_tests` e lo rende dipendente dalla DLL del progetto. La build definisce `LC_TEST_MEDIA` per la cartella dei campioni e `LC_TEST_LIBRARY` per la libreria effettiva della configurazione. Non sostituire il percorso con quello di una libreria installata di un’altra architettura.

Il target CTest avvia un unico processo con riepilogo breve per evitare di inizializzare Media Foundation da capo per ogni campione. Un solo risultato aggregato di CTest non significa che esista un solo caso GoogleTest. I preset di test dichiarati sono `x64` e `x86`; i comandi di sviluppo vanno eseguiti dalla radice dopo la corrispondente compilazione.

[installation.ps1](installation.ps1) prova invece il pacchetto finito: lo installa per tutti gli utenti, decodifica alcuni campioni, lo rimuove e controlla che non resti nulla. Modifica il computer e richiede un amministratore: è pensato per le macchine di compilazione.

<a id="sezione-02"></a>

## Che cosa copre ogni gruppo

| Gruppo | Domanda tecnica |
| --- | --- |
| Audio | Tono e numero di canali sono coerenti? L’uscita stereo conserva la combinazione attesa? |
| Decodifica | Il risultato coincide con il decoder indipendente e il percorso accelerato è coerente con la CPU? |
| Dolby Vision | Un film nei colori del profilo 5 diventa uguale allo stesso film in HDR10, con e senza scheda grafica? Istruzioni assenti o danneggiate non fanno danni? |
| Immagini | La resa attesa sopravvive alla lettura parziale e alla richiesta di una miniatura? |
| Struttura HEIF | Ritagli, rotazioni, immagini sovrapposte, livelli, opacità e dati in più pezzi danno l’immagine giusta, anche nei file che nessun telefono scrive? Un file incompleto mostra la parte che c’è? |
| Registrazione | La mappa dei decoder è completa e priva di identificatori ambigui? Gli elenchi dell’utente tornano com’erano dopo la rimozione? I componenti di Windows restano approvati? |
| Riproduzione | I file arrivano alla fine con il motore multimediale di Windows, lo stesso del lettore di Windows 11? E con le regole delle app Store? |
| Sorgente | Le tracce vengono descritte, consegnate e terminate con i tempi previsti? Un salto all’inizio dà gli stessi campioni dell’apertura, in ogni contenitore? Il soccorso accetta solo i file che Windows non riproduce, comprese le registrazioni incomplete e quelle con il nome sbagliato? |
| Sottotitoli | Ogni formato arriva al lettore con il testo, i colori e i tempi giusti, anche dopo un salto? `MediaPlayer`, la classe su cui è costruito il lettore di Windows 11, li mostra? La fine è nota prima dell’inizio? Si trovano anche quelli che il file non annuncia? |
| Televideo | Ogni Paese ha le sue lettere? Si vede solo ciò che sta nei riquadri, dove e con i colori scelti dall’emittente? Errori di un bit vengono corretti e pacchetti danneggiati ignorati? Le pagine le scrive [TeletextWriter](support/teletext_writer.cpp). |
| Linea del tempo | Nelle registrazioni il cui orologio ricomincia la durata è giusta e ogni salto porta dove porterebbe la lettura continua? Audio, immagini e sottotitoli restano insieme, senza pause? Letture danneggiate e bitrate variabile non ingannano? |
| Tempi delle immagini | Con i tempi di decodifica di un AVI le immagini escono in ordine e al momento giusto, anche quando ne manca qualcuna? |
| Trasformazioni | Il componente richiede prima i tipi e respinge quelli incompatibili? Offre solo immagini che il dispositivo grafico può contenere? |

I nomi seguenti sono ricavati dalle dichiarazioni `TEST`, `TEST_F` e `TEST_P`. Una dichiarazione parametrica può produrre più casi e un caso può dipendere dai dispositivi disponibili. Il prefisso `DISABLED_` indica una prova che richiede LibreCodecs installato per tutti gli utenti. Nessun esito è stato inferito dai nomi.

| File | Dichiarazioni | Suite e comportamento |
| --- | --- | --- |
| [audio_test.cpp](audio_test.cpp) | 7 | `SoundFile.HasTheRightToneOnEveryChannel`, `AudioDecoder.MixesForTwoSpeakers`, `AudioDecoder.UnderstandsDvdsTheWayWindowsReadsThem`, `AudioDecoder.UnderstandsDtsFromDvds`, `AudioDecoder.OnlyTakesPcmThatIsDescribedWrongly`, `AudioDecoder.UnderstandsAacWithItsOwnHeaders`, `AudioDecoder.DeliversPcm` |
| [decode_test.cpp](decode_test.cpp) | 2 | `VideoFile.MatchesIndependentDecoder`, `VideoFile.GpuMatchesCpu` |
| [dolby_vision_test.cpp](dolby_vision_test.cpp) | 9 | `DolbyVisionFilm.LooksLikeHdr10`, `DolbyVision.IsKeptFromOtherDecoders`, `DolbyVision.IsAnnouncedAsHdr10FromTheBeginning`, `DolbyVision.LooksTheSameOnGpuAndCpu`, `DolbyVision.LeavesTheStateOfTheDeviceAlone`, `DolbyVision.GoesOnWithTheLastInstructions`, `DolbyVision.LeavesOrdinaryColorsAlone`, `DolbyVision.RefusesDamagedInstructions`, `DolbyVision.KnowsTheCurveOfLight` |
| [heif_test.cpp](heif_test.cpp) | 27 | `Heif.CutsPictures`, `Heif.ShowsEverythingWhenTheCutIsWrong`, `Heif.FollowsInstructionsInTheirOrder`, `Heif.ShowsImagesInAnotherWay`, `Heif.LaysPicturesOnTopOfEachOther`, `Heif.LetsTheBackgroundShineThrough`, `Heif.AssemblesUnusualTiles`, `Heif.TreatsEveryTileLikeAnImage`, `Heif.LeavesMissingTilesBlack`, `Heif.RefusesImagesThatAreMadeOfTooMany`, `Heif.FindsTheDataEverywhere`, `Heif.ShowsAsMuchAsThereIs`, `Heif.IgnoresWhatFollowsThePicture`, `Heif.FindsMetadataAndForgetsTheOrientation`, `Heif.CutsAndStretchesTheOpacity`, `Heif.TakesTheOpacityLiterally`, `Heif.ShowsPicturesWithoutTheirDamagedOpacity`, `Heif.DividesColorsByTheOpacity`, `Heif.BelievesTheFileMoreThanThePicture`, `Heif.ShowsPicturesInStrangeColors`, `Heif.ShowsGreyAsItIs`, `Heif.ChoosesALayer`, `Heif.DecodesPicturesThatNeedOthers`, `Heif.ShowsTheFirstPictureOfAFilm`, `Heif.UsesTheSmallVersionForThumbnails`, `Heif.ConvertsThumbnailsToTheColorsOfTheScreen`, `Heif.SurvivesDamage` |
| [image_test.cpp](image_test.cpp) | 11 | `PictureFile.LooksLikeTheOriginal`, `PictureFile.CanBeReadInPieces`, `PictureFile.HasProfileAndMetadata`, `PictureFile.SurvivesDamage`, `ImageDecoder.DeclaresWhatItCanDo`, `ImageDecoder.RefusesOtherFiles`, `ImageDecoder.WorksOnSeveralThreads`, `Thumbnail.ShowsThePicture`, `Thumbnail.KeepsTransparency`, `Thumbnail.WorksForVideo`, `Thumbnail.FailsForOtherFiles` |
| [picture_times_test.cpp](picture_times_test.cpp) | 3 | `PictureTimes.FollowTheOrderInWhichPicturesAreShown`, `PictureTimes.SurviveLostPictures`, `PictureTimes.StayAsTheyAreWhenTheSourceKnowsThem` |
| [player_test.cpp](player_test.cpp) | 2 | `PlayerFile.PlaysToTheEnd`, `Player.JumpsToOtherPlaces` |
| [setup_test.cpp](setup_test.cpp) | 12 | `CodecTable.HasADecoderForEverything`, `CodecTable.IsUnambiguous`, `CodecTable.KnowsTheNamesOfWindows`, `CodecTable.AgreesWithFFmpegAboutNames`, `Support.AsksForWhatNobodyElseDecodes`, `Containers.AreWellFormed`, `RegistrationTest.LeavesNothingBehind`, `RegistrationTest.RespectsOtherPrograms`, `RegistrationTest.MakesThumbnailsOfFilmsWhenNobodyElseDoes`, `RegistrationTest.SetsUpStoreAppsForTheUser`, `RegistrationTest.KeepsTheComponentsOfWindowsApproved`, `RegistrationTest.TakesOnlyWhatIsAskedFor` |
| [source_test.cpp](source_test.cpp) | 39 | `ContainerFile.IsDescribed`, `MediaSource.DeliversEveryFrame`, `MediaSource.ReturnsTheTokenOfTheRequest`, `MediaSource.PausesAndContinues`, `MediaSource.TellsTheEndAgainAfterAPause`, `MediaSource.TakesCallsWithoutWaitingForTheEvents`, `MediaSource.SeeksToTheKeyFrameBefore`, `MediaSource.AnswersRequestsMadeRightAfterTheStart`, `MediaSource.StartsAgainAfterStop`, `MediaSource.SeekingGivesTheSamePictures`, `MediaSource.JumpsToTheBeginningAndToTheEnd`, `MediaSource.PlaysBareStreamsAgain`, `MediaSource.KnowsTheOrientationOfPhones`, `MediaSource.KeepsWhatOthersCannotDecode`, `MediaSource.KeepsLosslessVideo`, `MediaSource.KnowsTheTimesInBareStreams`, `MediaSource.TellsHowManyPicturesWait`, `MediaSource.LetsWindowsFindTheLoudspeakersOfAac`, `RescueHandler.TakesWhatWindowsCannotPlay`, `RescueHandler.KnowsWhatWindowsSeesInBroadcasts`, `RescueHandler.SurvivesWrongAnnouncements`, `Demuxer.GoesOnWhenTimesStartOver`, `Demuxer.DoesNotBelieveASingleWrongTime`, `RescueHandler.LeavesLongFilesFromDvds`, `RescueHandler.TakesDvdsWithSubtitles`, `RescueHandler.TakesBroadcastsThatSayTooLittle`, `RescueHandler.TakesFilmsThatBeginWithSomethingElse`, `RescueHandler.TakesFilesWithTheWrongName`, `RescueHandler.LeavesBroadcastsWithoutSubtitles`, `RescueHandler.LeavesWhatOnlyWindowsMayKnow`, `RescueHandler.TakesSoundOfOldQuickTimeFiles`, `RescueHandler.TakesPcmOfOtherProcessors`, `RescueHandler.KnowsWhichAacIsUnusual`, `MediaSource.OpensSoundsMadeByApple`, `MediaSource.GoesAwayAfterShutdown`, `MediaSource.RefusesOtherFiles`, `InputStream.EndsWhereTheDataEnds`, `SampleEntry.MayEndAnywhere`, `DamagedFile.DoesNoHarm` |
| [store_app_test.cpp](store_app_test.cpp) | 1 | `StoreApp.DISABLED_PlaysWhatWindowsCannot` |
| [subtitle_test.cpp](subtitle_test.cpp) | 28 | `Language.HasTwoLettersIfPossible`, `Subtitles.AreOfferedWhenWindowsCanShowThem`, `Subtitles.CanBeToldApart`, `Subtitles.HaveNoInstructionsInTheirText`, `Subtitles.KeepTheStylesOfQuickTime`, `Subtitles.MayEndAnywhere`, `Subtitles.ArePutTogether`, `DiscPictures.HaveRunsOfEveryLength`, `DiscPictures.MayBeLarge`, `DiscPictures.HaveTheRightColors`, `DvdPictures.CanBeSeenWithoutTheirColors`, `DvdPictures.HaveADarkOutline`, `DvdPictures.HaveTheirPlaceOnAWholeScreen`, `Subtitles.MayBeDescribedWrongly`, `Demuxer.DescribesTheSubtitles`, `Demuxer.ReadsSubtitlesWhenAsked`, `Demuxer.FindsWhatIsSeenAfterAJump`, `Demuxer.KnowsHowLongSubtitlesAreSeen`, `Demuxer.DividesLongSubtitles`, `Demuxer.ShowsWhatIsThereWhenSomebodyBeginsToWatch`, `Demuxer.ReadsAheadForThoseWhoWatch`, `Demuxer.FindsPagesThatNobodyAnnounces`, `Demuxer.FindsSubtitlesThatComeLate`, `AppPlayer.PlaysWithoutAPlaceForThePictures`, `AppPlayer.ShowsSubtitles`, `AppPlayer.ShowsSubtitlesOfBluRayDiscs`, `AppPlayer.ShowsSubtitlesOfBroadcasts`, `AppPlayer.ShowsSubtitlesAfterAJump` |
| [teletext_test.cpp](teletext_test.cpp) | 11 | `Teletext.ShowsWhatIsInBoxes`, `Teletext.KnowsWhatBelongsToAPage`, `Teletext.KnowsTheAlphabets`, `Teletext.KnowsTheRegion`, `Teletext.AddsLetters`, `Teletext.RepairsSingleMistakes`, `Teletext.SurvivesDamage`, `TeletextSubtitles.AreSeenFromTheBeginningOfThePage`, `TeletextSubtitles.DoNotBelieveDamagedPackets`, `TeletextSubtitles.AreWhereTheyShouldBe`, `TeletextSubtitles.HaveThePagesThatAreAnnounced` |
| [timeline_test.cpp](timeline_test.cpp) | 16 | `Timeline.FindsEveryRecording`, `Timeline.IsNotNeededForOrdinaryFiles`, `Timeline.LeavesOutWhatNobodyHasRecorded`, `Timeline.IgnoresDamage`, `Timeline.KnowsTheClocksOfDvds`, `Timeline.LeadsThroughRecordingsPutTogether`, `Timeline.KeepsTheSubtitlesOfEveryRecording`, `Timeline.HasNoPauseBetweenRecordings`, `Timeline.KeepsTheStreamsTogether`, `Timeline.GoesOnWithoutLookingAhead`, `Timeline.KnowsWhatComesRightBeforeAnotherRecording`, `Timeline.GoesOnAfterADay`, `Timeline.LeavesOutWhatWasBeforeTheRecording`, `Demuxer.DoesNotBelieveAWrongTimeAtTheBeginning`, `RescueHandler.TakesRecordingsWhoseClockStartsOver`, `Demuxer.PlaysTheFirstProgram` |
| [transform_test.cpp](transform_test.cpp) | 26 | `VideoTransform.AsksForTypesFirst`, `VideoTransform.RefusesOtherTypes`, `VideoTransform.OnlyTestsWhenAsked`, `VideoTransform.DescribesThePictures`, `VideoTransform.ShowsWhatTheContainerWantsToBeSeen`, `VideoTransform.AnnouncesTheFirstPicture`, `VideoTransform.TakesInputOrGivesOutputButNeverRefusesBoth`, `VideoTransform.GoesOnAfterDrain`, `VideoTransform.ForgetsEverythingOnFlush`, `VideoTransform.AnnouncesNewPictureSizes`, `VideoTransform.TakesNewInputTypesOnTheWay`, `VideoTransform.GoesOnWithNewColors`, `VideoTransform.SkipsDamagedFrames`, `VideoTransform.HasNoDelayWhenAsked`, `VideoTransform.DecodesOnlyKeyFramesForThumbnails`, `VideoTransform.WorksWithAndWithoutDevice`, `VideoTransform.RefusesDevicesThatCannotHoldVideo`, `VideoTransform.OffersWhatTheDeviceCanHold`, `VideoTransform.KnowsTheDepthInAdvance`, `VideoTransform.KeepsTheBrightnessOfFilmsWithoutColor`, `VideoTransform.DecodesFilmsWithAnUnusualMatrix`, `VideoTransform.OffersPhotosAsMicrosoftNeedsThem`, `Color.HasPrimariesThatFitTheMatrix`, `FrameWriter.ReadsNothingBeyondThePicture`, `FrameWriter.CopiesWithoutLoss`, `PictureFormat.AllShowTheSame` |

<a id="sezione-03"></a>

## Campioni, riferimenti e riproducibilità

Le risorse di prova comprendono contenitori e flussi elementari, immagini e file di confronto per i fotogrammi. Conservare insieme il file di input, il riferimento e la procedura di generazione. Una variazione di conversione del colore, intervallo dei valori, profondità o ordinamento dei campioni può cambiare il confronto numerico senza che la traccia non sia stata letta. Prima di rinnovare una baseline spiegare quale variazione è attesa ed effettuare un controllo indipendente.

Per una regressione registrare versione della libreria, architettura, sistema, presenza della GPU, classe di test e formato elaborato. Una prova su CPU non vale come verifica del percorso Direct3D. Non sostituire i campioni con file riservati, non pubblicare materiali non redistribuibili e tenere separati i risultati locali dai file di riferimento versionati.

### Dalle dichiarazioni agli ingressi

La matrice comprende **194 dichiarazioni di regressione**. Non include prove aggiunte solo in locale. La [matrice input–riferimento](media/README.md) separa i casi parametrizzati, le dimensioni attese e la scelta della sorgente. Per le regressioni su MXF e 4:2:2 controllare innanzitutto il sottotipo prodotto da `MediaSource.KeepsWhatOthersCannotDecode`, poi il formato di memoria richiesto al decoder. Un errore in uno stadio non si diagnostica aggiornando i riferimenti dell’altro.

### Cosa prova l’installazione completa

Il [test del pacchetto](installation.ps1) non è parte del semplice confronto fra frame. Su un ambiente isolato predisposto per la CI avvia l’installazione per macchina, verifica la voce di rimozione, prova stato e decodifica di sei ingressi sintetici (HEVC, AV1, MPEG-2, FLV, DTS e H.264 4:2:2 a 10 bit), controlla che in altri tre (FLAC e AAC 5.1 descritto dal flusso, in MP4 e in un flusso di trasporto) il suono duri quanto deve, riproduce alcuni file con le regole delle app Store tramite `StoreApp.DISABLED_PlaysWhatWindowsCannot` e verifica dopo la rimozione cartella del programma, voce di disinstallazione e classi note nelle due viste controllate. Non certifica l’assenza di ogni traccia in tutti i profili Windows. Un’interruzione anticipata può lasciare il sistema modificato.

Per distinguere la verifica sui binari locali dalla prova sullo ZIP già estratto vedere il [percorso di distribuzione](../tools/README.md). La documentazione deriva dalla lettura delle prove, non da un’esecuzione che abbia modificato la macchina.
