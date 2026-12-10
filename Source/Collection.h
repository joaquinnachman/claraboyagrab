#pragma once

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <atomic>
#include <functional>
#include <vector>

#include "Common.h"
#include "Resolver.h"
#include "Search.h"

/*  Discos y playlists enteros.

    - YouTube, YouTube Music, SoundCloud, Bandcamp: yt-dlp lee la lista (sin bajar nada) y
      cada tema se baja tal cual.
    - Spotify, Apple Music, Deezer: se lee la lista (título, artista, duración de cada tema)
      y cada uno se busca en YouTube Music, como un tema suelto. Si aparece el mismo tema del
      mismo artista con la misma duración, se baja solo; si no, te pregunta cuál.

    Todo va a una carpeta con el nombre del disco o la playlist, numerado en orden.
*/
namespace grab
{
    class Engine;

    struct CollectionTrack
    {
        enum class Match { direct, waiting, searching, found, unsure, notFound };

        int number = 0;               // posición en el disco o la playlist (desde 1)
        juce::String title, artist;
        bool titleIsGuess = false;    // sacado del link (SoundCloud no da los títulos en la lista)
        double durationSec = 0.0;
        juce::String url;             // directo (YouTube, SoundCloud, Bandcamp): se baja este link
        juce::String videoId;         // si es de YouTube: sirve para el preview
        juce::String sourceUrl;       // streaming: el link del tema en su plataforma (para elegir a mano)

        Match match = Match::direct;
        Candidate best;               // streaming: lo que se encontró en YouTube Music

        bool canDownloadNow() const noexcept { return match == Match::direct || match == Match::found; }
        juce::String previewVideoId() const  { return match == Match::direct ? videoId : best.videoId; }
        juce::String previewUrl() const      { return match == Match::direct ? url : best.url(); }
    };

    struct Collection
    {
        bool isAlbum = false;
        juce::String platform, title, owner;   // owner: artista del disco o quien armó la playlist
        juce::String coverUrl;
        bool needsMatching = false;            // Spotify, Apple Music, Deezer
        juce::String singleUrl;                // link de un video dentro de una playlist: ese video solo
        std::vector<CollectionTrack> tracks;
        int totalCount = 0;                    // cuántos tiene en realidad (si es más que lo que se lee)
        juce::String error;

        double totalDuration() const;
        /** "Artista - Disco" o el nombre de la playlist, apto para carpeta. */
        juce::String folderName() const;
    };

    constexpr int maxCollectionTracks = 300;

    /** ¿Es el link de un disco o una playlist? (sin red) */
    bool isCollectionLink (const juce::String& input, juce::String& platform);

    /** Lee la lista de temas. Bloquea: usar en un hilo. */
    Collection fetchCollection (const juce::String& input, Engine& engine, const std::function<bool()>& shouldStop);

    //==============================================================================
    // Funciones puras (se prueban sin red)
    juce::String spotifyCollectionId (const juce::String& url, bool& isAlbum);
    juce::String deezerCollectionId (const juce::String& url, bool& isAlbum);
    juce::String appleAlbumId (const juce::String& url);
    bool isYouTubeMix (const juce::String& listId);

    Collection parseSpotifyCollectionEmbed (const std::string& html);
    Collection parseDeezerCollection (const juce::var& collection, const juce::var& tracks, bool isAlbum);
    Collection parseItunesAlbum (const juce::var& lookup);
    Collection parseYtdlpPlaylist (const juce::var& json, const juce::String& platform);
    juce::String titleFromSlug (const juce::String& url);

    /** Qué tan seguro es lo que se encontró para un tema de streaming. */
    CollectionTrack::Match judgeMatch (const std::vector<Candidate>& ranked);

    /** Qué hacer al tocar BAJAR: lo que se baja ya, y lo que elegís vos (uno por uno). */
    struct CollectionPlan
    {
        struct Download { juce::String url, titleHint, artistHint; int number = 0; };
        struct ToChoose { juce::String query; int number = 0; };   // link del tema en su plataforma, o "artista tema"

        juce::String folder;
        std::vector<Download> now;
        std::vector<ToChoose> toChoose;
    };

    CollectionPlan planDownload (const Collection&, const std::vector<bool>& checked);

    //==============================================================================
    /** Lee un disco o playlist y, si hace falta, busca cada tema en YouTube Music.
        Vive en el procesador: si cerrás la ventana del plugin sigue trabajando. */
    class CollectionLoader : private juce::Thread
    {
    public:
        struct State
        {
            enum class Phase { idle, loading, matching, ready, failed };

            int generation = 0;
            Phase phase = Phase::idle;
            juce::String link;
            Collection collection;
            int searched = 0;          // temas ya buscados (streaming)

            bool busy() const noexcept { return phase == Phase::loading || phase == Phase::matching; }
        };

        explicit CollectionLoader (Engine&);
        ~CollectionLoader() override;

        int request (const juce::String& link);
        void clear();
        State getState() const;
        juce::uint32 getRevision() const noexcept { return revision.load(); }

        /** Solo para capturas y pruebas. */
        void injectForTesting (const State&);

    private:
        void run() override;
        void matchAll (int generation, Collection&);
        void publish (int generation, const std::function<void (State&)>&);
        bool isStale (int generation) const { return threadShouldExit() || generation != latestGen.load(); }

        Engine& engine;
        mutable juce::CriticalSection lock;
        juce::String pendingLink;
        bool hasPending = false;
        State state;
        std::atomic<int> latestGen { 0 };
        std::atomic<juce::uint32> revision { 1 };

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CollectionLoader)
    };
}
