#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <map>

#include "PluginProcessor.h"
#include "BrandLook.h"

class GrabEditor final : public juce::AudioProcessorEditor,
                         private juce::Timer,
                         private juce::ListBoxModel,
                         private juce::KeyListener
{
public:
    explicit GrabEditor (GrabProcessor&);
    ~GrabEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    //==============================================================================
    // Lista de descargas (en curso, con error, y el historial)
    struct Item
    {
        enum class Kind { active, failed, file };

        Kind kind = Kind::file;
        int jobId = 0;
        juce::File file;
        juce::String title, sub;
        float progress = -1.0f;

        bool draggable() const noexcept { return kind == Kind::file; }
    };

    const Item* getItem (int row) const;
    void rowClicked (int row, bool onRightZone);
    void rowDoubleClicked (int row);
    void showRowMenu (int row, juce::Component* target);
    juce::File dragFileForRow (int row) const;

    //==============================================================================
    // Resultados del buscador
    const grab::Searcher::Result& getSearchResult() const { return searchResult; }
    int getHighlighted() const noexcept                   { return highlighted; }
    void setHighlighted (int);
    void pick (int index);
    juce::Image getThumb (const juce::String& url)        { return processorRef.thumbs.get (url); }

    // Disco o playlist entero
    const grab::CollectionLoader::State& getCollectionState() const { return collectionState; }
    bool isTrackChecked (int index) const;
    void toggleTrack (int index);
    void setAllTracks (bool checked);
    int checkedTrackCount() const;
    void downloadCollection();
    void downloadSingleFromCollection();
    void closeCollection();
    void toggleCollectionPreview (int index);
    void prefetchCollectionTrack (int index);
    void showCollectionForTesting (const grab::CollectionLoader::State&, const std::vector<bool>& checked);

    // Preview (escuchar 30 s antes de bajar)
    void togglePreview (int index);
    void hoverThumb (int index, bool over);   // al pasar por la tapa se resuelve el link por adelantado
    const grab::PreviewPlayer::Status& getPreviewStatus() const { return previewStatus; }
    bool previewGoesThroughHost() const                   { return engine.followsHostRate(); }

    const BrandFonts& getFonts() const { return *fonts; }
    grab::Engine& getEngine()          { return engine; }
    grab::Updater& getUpdater()        { return *processorRef.updater; }

    /** Para capturas y pruebas. */
    void setInputTextForTesting (const juce::String& t) { setInputSilently (t); }
    void showResultsForTesting (const grab::Searcher::Result&, int queueIndex, int queueTotal, int highlight);

private:
    class Row;
    class ToolsBanner;
    class UpdateBanner;
    class ResultsPanel;
    class CollectionPanel;

    void timerCallback() override;
    int getNumRows() override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow (int row, bool selected, juce::Component* existing) override;
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;

    void startFromUI();
    void handleTyping();
    void requestSearch (const juce::String& text, bool resolveLink, const grab::TrackQuery& expected = {});
    void setSearchKind (grab::SearchKind);
    void openNextPending();
    void advanceAfterPick();
    void closeResults();
    void showResults (bool);
    bool resultsVisible() const;
    bool collectionVisible() const;
    void openCollection (const juce::String& link);
    void updateBodyVisibility();
    void setInputSilently (const juce::String&);
    void updateGoButton();

    void showSettings();
    void chooseFolder();
    void rebuildItems();
    void updateBanner();
    void updateUpdateBanner();
    void updateFolderLabel();
    void toast (const juce::String&, bool isError = false);
    juce::String fileInfo (const juce::File&);

    GrabProcessor& processorRef;
    grab::Engine& engine;
    grab::Searcher& searcher;
    BrandLook look;
    juce::SharedResourcePointer<BrandFonts> fonts;
    juce::Image logo;

    juce::TextEditor input;
    juce::TextButton goButton, folderButton, settingsButton, clearButton;
    std::unique_ptr<ToolsBanner> banner;
    std::unique_ptr<UpdateBanner> versionBanner;
    std::unique_ptr<ResultsPanel> results;
    std::unique_ptr<CollectionPanel> collectionPanel;
    juce::ListBox list;

    std::vector<Item> items;
    std::map<juce::String, juce::String> infoCache;
    juce::AudioFormatManager formats;
    std::unique_ptr<juce::FileChooser> chooser;

    // Buscador
    grab::Searcher::Result searchResult;
    grab::SearchKind searchKind = grab::SearchKind::songs;
    juce::StringArray pending;
    int pendingTotal = 0, pendingIndex = 0;
    int highlighted = -1;
    grab::PreviewPlayer::Status previewStatus;
    juce::uint32 lastPreviewRevision = 0;
    int hoverRow = -1, prefetchedGeneration = 0;
    juce::uint32 hoverSince = 0, resultsStableSince = 0;
    juce::String lastPrefetchId;
    void prefetchItem (int index);
    juce::uint32 searchDue = 0, lastSearchRevision = 0, lastThumbRevision = 0;
    juce::String lastLinkRequested;

    // Disco o playlist
    grab::CollectionLoader::State collectionState;
    std::vector<bool> collectionChecked;
    juce::uint32 lastCollectionRevision = 0;
    int collectionPrefetchedGeneration = 0;
    juce::String lastCollectionRequested;

    // Temas de un disco que hay que elegir a mano: a qué carpeta y con qué número van
    std::map<juce::String, std::pair<juce::String, int>> pendingTargets;
    juce::String currentTargetFolder;
    int currentTargetNumber = 0;
    bool suppressTyping = false;

    juce::uint32 lastRevision = 0, lastRebuild = 0, toastUntil = 0;
    juce::String lastSignature, toastText;
    bool toastError = false, toolsWereBusy = false, awaitingUpdateCheck = false;
    juce::uint32 lastUpdaterRevision = 0;
    juce::File lastFolder;
    juce::Rectangle<int> headerArea, hintArea, listHeaderArea, footerInfoArea, footerArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GrabEditor)
};
