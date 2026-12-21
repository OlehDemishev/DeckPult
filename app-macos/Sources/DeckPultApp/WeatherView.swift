import DeckPultCore
import DeckPultLayouts
import SwiftUI

/// Chooses the city whose weather the decks show: type a name, pick one of the places found. Lives in Settings.
struct WeatherView: View {
    let service: WeatherService
    let strings: Strings

    @State private var name = ""
    @State private var places: [WeatherCity] = []
    @State private var busy = false
    @State private var problemKey: String?

    private var query: String { name.trimmingCharacters(in: .whitespaces) }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(strings["weather.explain"]).fixedSize(horizontal: false, vertical: true)
            if let city = service.city {
                Text(strings["weather.current_city", ["city": title(city)]]).foregroundStyle(.secondary)
            }
            HStack {
                TextField(strings["weather.city"], text: $name, prompt: Text(strings["weather.city"]))
                    .labelsHidden()
                    .textFieldStyle(.roundedBorder)
                    .onSubmit(search)
                Button(strings["weather.search"], action: search).disabled(busy || query.isEmpty)
            }
            if let problemKey { Text(strings[problemKey]).foregroundStyle(.red) }
            ForEach(places, id: \.self) { place in
                Button(title(place)) { choose(place) }.buttonStyle(.link)
            }
            HStack {
                Text(strings["weather.source"]).font(.footnote).foregroundStyle(.secondary)
                Spacer()
                if service.city != nil {
                    Button(strings["weather.turn_off"], role: .destructive) { choose(nil) }
                }
            }
        }
    }

    private func title(_ city: WeatherCity) -> String {
        city.region.isEmpty ? city.name : "\(city.name), \(city.region)"
    }

    private func search() {
        guard !busy, !query.isEmpty else { return }
        busy = true
        problemKey = nil
        places = []
        Task {
            defer { busy = false }
            do {
                places = try await service.search(query)
                if places.isEmpty { problemKey = "weather.not_found" }
            } catch {
                problemKey = "weather.no_answer"
            }
        }
    }

    private func choose(_ city: WeatherCity?) {
        do {
            try service.setCity(city)
            places = []
            name = ""
        } catch {
            problemKey = "weather.not_saved"
        }
    }
}
