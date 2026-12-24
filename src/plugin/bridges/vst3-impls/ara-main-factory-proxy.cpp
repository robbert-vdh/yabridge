// yabridge: a Wine plugin bridge
// Copyright (C) 2020-2026 Robbert van der Helm
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

#ifdef WITH_ARA

#include "ara-main-factory-proxy.h"

#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>

#include "../../../common/serialization/vst3/ara-document-controller.h"
#include "../vst3.h"
#include "ara-document-controller-proxy.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdelete-non-virtual-dtor"
IMPLEMENT_FUNKNOWN_METHODS(YaMainFactoryImpl,
                           ARA::IMainFactory,
                           ARA::IMainFactory::iid)
#pragma GCC diagnostic pop

namespace {

using PersistentFactory = YaMainFactoryImpl::PersistentFactory;

/**
 * Factories created so far, keyed by bridge pointer and factory ID. These stay
 * alive until their bridge is destroyed via release_persistent_factories().
 */
std::map<std::pair<const Vst3PluginBridge*, std::string>,
         std::unique_ptr<PersistentFactory>>&
persistent_factories() {
    static std::map<std::pair<const Vst3PluginBridge*, std::string>,
                    std::unique_ptr<PersistentFactory>>
        factories;
    return factories;
}

std::mutex& persistent_factories_mutex() {
    static std::mutex mutex;
    return mutex;
}

}  // namespace

YaMainFactoryImpl::YaMainFactoryImpl(Vst3PluginBridge& bridge,
                                     YaAraFactory&& factory) noexcept
    : bridge_(bridge),
      state_(&get_persistent_factory(bridge, std::move(factory))) {
    FUNKNOWN_CTOR
}

YaMainFactoryImpl::PersistentFactory& YaMainFactoryImpl::get_persistent_factory(
    Vst3PluginBridge& bridge,
    YaAraFactory&& factory) {
    std::lock_guard lock(persistent_factories_mutex());
    auto& slot =
        persistent_factories()[std::pair(&bridge, factory.factoryID)];
    if (slot) {
        return *slot;
    }

    slot = std::make_unique<PersistentFactory>();
    PersistentFactory* state = slot.get();
    state->factory = std::move(factory);

    // Capture the bridge and persistent state by pointer rather than capturing
    // `this`, since the IMainFactory COM object may be released by the host
    // long before createDocumentControllerWithDocument() is called.
    state->ara_factory = state->factory.to_ara_factory(
        [&bridge, state](
            const ARA::ARADocumentControllerHostInstance* hostInstance,
            const ARA::ARADocumentProperties* properties,
            native_size_t ara_dc_id)
            -> const ARA::ARADocumentControllerInstance* {
            try {
                const std::string doc_name =
                    (properties && properties->name) ? properties->name : "";

                std::ostringstream msg;
                msg << "[ARA] IMainFactory::createDocumentControllerWithDocument("
                    << "name=\"" << doc_name << "\", factoryID=\""
                    << state->factory.factoryID << "\")";
                bridge.logger_.log(msg.str());

                // Pre-register so host callbacks fired during
                // createDocumentControllerWithDocument can resolve ara_dc_id.
                const ARA::ARADocumentControllerInstance* dc_instance =
                    bridge.register_ara_document_controller(
                        ara_dc_id, hostInstance, &state->ara_factory);

                auto response = bridge.send_message(
                    YaAra::CreateDocumentController{
                        .instance_id = 0,
                        .ara_dc_id = ara_dc_id,
                        .factory_id = state->factory.factoryID,
                        .document_properties = YaAraDocumentProperties{
                            .name = doc_name}});

                return std::visit(
                    overload{
                        [&](uint64_t /*wine_dc_ref*/)
                            -> const ARA::ARADocumentControllerInstance* {
                            return dc_instance;
                        },
                        [&](const UniversalTResult&)
                            -> const ARA::ARADocumentControllerInstance* {
                            bridge.logger_.log(
                                "WARNING: createDocumentControllerWithDocument() "
                                "returned null from Wine side");
                            bridge.unregister_ara_document_controller(ara_dc_id);
                            return nullptr;
                        }},
                    std::move(response));
            } catch (const std::exception& e) {
                bridge.logger_.log(
                    std::string("WARNING: exception in "
                    "createDocumentControllerWithDocument(): ") + e.what());
                bridge.unregister_ara_document_controller(ara_dc_id);
                return nullptr;
            } catch (...) {
                bridge.logger_.log(
                    "WARNING: exception in "
                    "createDocumentControllerWithDocument(), returning null");
                bridge.unregister_ara_document_controller(ara_dc_id);
                return nullptr;
            }
        });

    return *state;
}

void YaMainFactoryImpl::release_persistent_factories(
    const Vst3PluginBridge& bridge) noexcept {
    std::lock_guard lock(persistent_factories_mutex());
    auto& factories = persistent_factories();
    for (auto it = factories.begin(); it != factories.end();) {
        if (it->first.first == &bridge) {
            it = factories.erase(it);
        } else {
            ++it;
        }
    }
}

// The factory lifetime is managed by the persistent registry; the destructor
// does not unregister it since the ARAFactory pointer must remain valid until
// the bridge is destroyed.
YaMainFactoryImpl::~YaMainFactoryImpl() noexcept {}

const ARA::ARAFactory* PLUGIN_API YaMainFactoryImpl::getFactory() {
    return &state_->ara_factory;
}

#endif  // WITH_ARA
