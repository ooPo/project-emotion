#pragma once

#include "bus/bus.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "sim/channel.h"
#include "sim/clock.h"
#include "sim/port.h"
#include "sim/scheduler.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

// A set of connected devices and the schedulers that run them. A machine description is a function
// that uses MachineBuilder, so a different machine is a different function. With more than one
// domain, a clock keeps them in step on threads of their own.
class Machine {
public:
    Machine(Machine&&) noexcept = default;
    Machine& operator=(Machine&&) = delete;
    ~Machine();

    void run_until(Tick target);

    // How many threads run the domains besides the first, which runs on the caller's: none runs
    // them all there. Each number gives the same results. Call it before the first run.
    void set_threads(std::size_t threads) {
        if (clock_) {
            clock_->set_threads(threads);
        }
    }

    // Clock::cut_steps(). In one domain, where nothing steps, it does nothing.
    void cut_steps(u64 seed) {
        if (clock_) {
            clock_->cut_steps(seed);
        }
    }

    // The first domain's scheduler, which is the only one in a machine of one domain.
    Scheduler& scheduler() { return *schedulers_.front(); }
    Scheduler& scheduler(std::size_t domain) { return *schedulers_.at(domain); }
    std::size_t domains() const { return schedulers_.size(); }

    // The furthest time any domain has reached.
    Tick latest_time() const;

    // Keeps host time in the clock's stats, for reporting them.
    void time_host() {
        if (clock_) {
            clock_->time_host();
        }
    }

    // Where host time and messages went, with more than one domain.
    std::optional<Clock::Stats> clock_stats() const {
        return clock_ ? std::optional{clock_->stats()} : std::nullopt;
    }

    // The whole machine as bytes. Saving first runs a little further, to a point where nothing is
    // midway through an instruction, and with domains, where nothing is in flight between them if
    // one comes soon, so that it can change the time slightly. A state saved with something in
    // flight only loads into a machine with the same domains.
    std::vector<u8> save_state();

    // Whether the last state saved can load into another layout.
    bool saved_portable() const { return portable_; }

    // Restores a state into a machine that hasn't run yet. A state from a machine with the same
    // layout of domains resumes exactly as that one would have gone on; one from another layout
    // resumes from the same point, delivering nothing late, but each layout runs its own way.
    void load_state(std::span<const u8> bytes);

private:
    friend class MachineBuilder;

    void serialize(StateArchive& archive);
    void serialize_native(StateArchive& archive);
    bool all_parked() const;
    // Whether a state saved now can load into any layout: nothing in flight between domains,
    // and no channel between them holding more than it could in one domain.
    bool portable_now();

    // Each device's and channel's part of a state: what any layout can load, and what only
    // this layout can, if anything.
    struct Serializer {
        std::function<void(StateArchive&)> portable;
        std::function<void(StateArchive&)> native;
    };

    Machine(Tick slice, Tick window) : slice_{slice}, window_{window} {
        schedulers_.push_back(std::make_unique<Scheduler>(slice));
    }

    Tick slice_;
    Tick window_;

    // Destroyed in reverse order: the clock's threads stop first, then devices, which use
    // channels, and both use the schedulers. The pointers are type-erased because a machine only
    // owns these objects, and never uses them.
    std::vector<std::unique_ptr<Scheduler>> schedulers_;
    std::vector<std::shared_ptr<void>> channels_;
    std::vector<Serializer> serializers_;
    std::vector<std::function<bool()>> channels_fit_; // Each channel between domains
    bool portable_ = true; // Whether the state being saved can load into another layout
    std::vector<std::shared_ptr<void>> devices_;
    std::unique_ptr<Clock> clock_;
};

// A device in another domain, as the leading domain's bus sees it. Each access waits until that
// domain stands at the accessor's time, so it sees the device exactly as it is then.
//
// Registers that software polls are the exception. Waiting on every pass of a polling loop costs
// a step of the other domain each time, so a polled register answers from the last read, if that
// was at most `polled_age` ago and nothing has been written to the device since. That depends
// only on guest time, so runs still repeat exactly.
class RemoteDevice : public IoDevice {
public:
    void serialize(StateArchive& archive) { archive(polled_); }

    // 256 EE cycles: under a microsecond, and a few dozen passes of a polling loop.
    static constexpr Tick polled_age = 256 * ticks_per_ee_cycle;

    RemoteDevice(Clock* clock, Scheduler& from, Scheduler& to, IoDevice& device)
        : clock_{clock}, from_{from}, to_{to}, device_{device} {}

    // A register, by address and size in bytes, that may answer from a recent read.
    void poll(u32 address, unsigned bytes) { polled_.push_back({address, bytes, {}, 0, false}); }

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

private:
    struct Polled {
        u32 address;
        u32 bytes;
        u128 value;
        Tick read_at;
        bool valid;
    };

    u128 read_now(u32 address, unsigned bytes);
    u128 read_polled(u32 address, unsigned bytes);

    Clock* clock_;
    Scheduler& from_;
    Scheduler& to_;
    IoDevice& device_;
    std::vector<Polled> polled_;
};

class MachineBuilder {
public:
    // The lookahead: how far the leading domain may run ahead of the slowest follower, and so how
    // long a follower's messages take to reach it. Domains step a quarter of it at a time, so
    // the slack lets them run alongside each other. 8,192 EE cycles (28 µs) gained most of what
    // 16,384 did in the benchmark scenes, with half the delay.
    static constexpr Tick default_window = 8192 * ticks_per_ee_cycle;

    explicit MachineBuilder(Tick slice = Scheduler::default_slice, Tick window = default_window)
        : machine_{slice, window} {}

    // Devices added after this live in `domain`, which is created if it's new. Domain 0 runs on
    // the caller's thread.
    void use_domain(std::size_t domain);

    // Creates a device, passing its domain's scheduler as its first constructor argument if it
    // takes one. The reference stays valid for the life of the machine.
    template <class T, class... Args> T& add(Args&&... args) {
        Scheduler& scheduler = *machine_.schedulers_[current_];
        std::shared_ptr<T> device;
        if constexpr (std::constructible_from<T, Scheduler&, Args...>) {
            device = std::make_shared<T>(scheduler, std::forward<Args>(args)...);
        } else {
            device = std::make_shared<T>(std::forward<Args>(args)...);
        }
        T& reference = *device;
        places_.push_back({reinterpret_cast<const char*>(&reference), sizeof(T), current_});
        if constexpr (requires(StateArchive& archive) { reference.serialize(archive); }) {
            machine_.serializers_.push_back({[&reference](StateArchive& archive) {
                                                 archive.section(typeid(T).name());
                                                 reference.serialize(archive);
                                             },
                                             {}});
        }
        machine_.devices_.push_back(std::move(device));
        return reference;
    }

    // Connects two ports. Between domains, the writer's channel hands each item to the clock,
    // which delivers it to the reader's channel at its time, and holds it until the reader takes
    // it.
    // For the realtime machine's overlap (docs/overlap.md): a channel between domains that can
    // carry a list in flight. fly(true) gives it room for `stretched` items and stops the
    // reader telling the writer what it takes, which is counted; fly(false) tells it all at
    // once and puts the room back. Both are called by the leader with the reader's domain
    // standing at its time. told() is how many times the reader has told the writer anything.
    // Left empty where the two ends share a domain.
    struct ChannelFlight {
        std::size_t stretched = 0;
        std::function<void(bool)> fly;
        std::function<u64()> told;
    };

    template <class T>
    void connect(Output<T>& from, Input<T>& to, std::string name, std::size_t capacity,
                 ChannelFlight* flight = nullptr) {
        assert(from.channel_ == nullptr && to.channel_ == nullptr);

        const std::size_t sender = domain_of(&from);
        const std::size_t receiver = domain_of(&to);
        const std::size_t own_capacity = capacity; // As it is in one domain

        // Word that the reader has taken an item reaches the writer up to a lookahead late, and
        // the reader may stand a lookahead behind, so a writer sending one item every bus cycle
        // needs a lookahead's worth of EE cycles of room not to wait for a reader that keeps up.
        if (sender != receiver) {
            capacity = std::max<std::size_t>(capacity, machine_.window_ / ticks_per_ee_cycle);
        }

        auto outbox = make_channel<T>(sender, name, capacity);
        from.channel_ = outbox;
        to.channel_ = sender == receiver ? outbox : make_channel<T>(receiver, name, capacity);
        add_channel_state(outbox, to.channel_, name, own_capacity);

        if (sender == receiver) {
            return;
        }
        add_route(sender, receiver);
        if constexpr (!std::is_same_v<T, u128>) {
            throw std::logic_error{"a channel between domains must carry quadwords"};
        } else {
            // The writer's channel keeps each item it sends until the reader takes it out, and
            // hears so as a message back, so a writer fills it as it would the reader's FIFO,
            // only later: a writer is never more than the channel's capacity ahead of its reader.
            Clock* clock = machine_.clock_.get();
            const auto writer = static_cast<u32>(sender);
            const auto reader = static_cast<u32>(receiver);
            add_route(receiver, sender);
            // Marked items take a stream of their own, which keeps their place among the others,
            // since the clock delivers each sender's messages in the order they were sent.
            // A message's items go in quietly, and the reader hears once they're in, as it would
            // have from each: every reader across domains waits or schedules on data, never runs.
            const auto tell = [inbox = to.channel_] { inbox->tell_pushed(); };
            const u32 stream = clock->add_stream(
                *machine_.schedulers_[receiver],
                [inbox = to.channel_](const u128& item) {
                    return inbox->try_push_remote_quietly(item, false);
                },
                tell);
            clock->set_stream_run(stream, [inbox = to.channel_](std::span<const u128> items) {
                return inbox->push_remote_run_quietly(items, false);
            });
            const u32 marked_stream = clock->add_stream(
                *machine_.schedulers_[receiver],
                [inbox = to.channel_](const u128& item) {
                    return inbox->try_push_remote_quietly(item, true);
                },
                tell);
            const u32 taken = clock->add_handler(
                [outbox](const Clock::Arguments& arguments) { outbox->discard(arguments[0]); });
            to.channel_->set_on_room([clock, stream] { clock->room(stream); }); // Either stream
            if (flight != nullptr) {
                struct State {
                    std::atomic<bool> flying{false};
                    std::atomic<std::size_t> untold{0};
                    std::atomic<u64> told{0};
                };
                auto state = std::make_shared<State>();
                to.channel_->set_on_taken([clock, reader, writer, taken, state](std::size_t count) {
                    if (state->flying.load(std::memory_order_relaxed)) {
                        state->untold.fetch_add(count, std::memory_order_relaxed);
                        return;
                    }
                    state->told.fetch_add(1, std::memory_order_relaxed);
                    clock->post(reader, writer, taken, Clock::Arguments{static_cast<u32>(count)});
                });
                flight->fly = [state, outbox, inbox = to.channel_,
                               stretched = flight->stretched](bool flying) {
                    if (flying) {
                        outbox->stretch(stretched);
                        inbox->stretch(stretched);
                        state->flying.store(true, std::memory_order_relaxed);
                        return;
                    }
                    state->flying.store(false, std::memory_order_relaxed);
                    inbox->unstretch();
                    outbox->unstretch();
                    outbox->discard(state->untold.exchange(0) + inbox->take_untold());
                };
                flight->told = [state] { return state->told.load(std::memory_order_relaxed); };
            } else {
                to.channel_->set_on_taken([clock, reader, writer, taken](std::size_t count) {
                    clock->post(reader, writer, taken, Clock::Arguments{static_cast<u32>(count)});
                });
            }
            outbox->set_on_data([outbox, clock, writer, stream, marked_stream] {
                clock->send(writer, outbox->newest_marked() ? marked_stream : stream,
                            outbox->newest());
            });
            // A run of unmarked items goes to the clock as one.
            outbox->set_on_run([clock, writer, stream](std::span<const u128> items) {
                clock->send_run(writer, stream, items);
            });
        }
    }

    // Connects a second writer to a channel that already exists, such as a FIFO that both a DMA
    // channel and registers feed. Both writers must be in the reader's domain.
    template <class T> void share_input(Output<T>& extra, const Input<T>& to) {
        assert(extra.channel_ == nullptr && to.channel_ != nullptr);
        assert(domain_of(&extra) == domain_of(&to));
        extra.channel_ = to.channel_;
    }

    // A callback for `from` that calls `action` in `to`'s domain: at once in the same domain, or as
    // a message at the sender's time from another, with the arguments it was given. Arguments are
    // up to four integers or flags, which travel between domains as plain data.
    template <class Action> auto link(const void* from, const void* to, Action action) {
        return link_with(from, to, std::move(action), argument_types<Action>{});
    }

    // A link's calls by the many, each call's arguments up to four 32-bit words, for a sender that
    // makes many calls together at one time: what `action` would have had from as many calls of
    // a link, from another domain. In the same domain, where the calls cost nothing to make one
    // at a time, it's empty, and the sender calls one at a time.
    template <class Action>
    std::function<void(std::span<const Clock::Arguments>)>
    link_many(const void* from, const void* to, Action action) {
        const std::size_t sender = domain_of(from);
        const std::size_t receiver = domain_of(to);
        if (sender == receiver) {
            return {};
        }
        add_route(sender, receiver);
        Clock* clock = machine_.clock_.get();
        const u32 handler =
            clock->add_handler([action](const Clock::Arguments& arguments) { action(arguments); });
        return [clock, sender, receiver, handler](std::span<const Clock::Arguments> calls) {
            clock->post_many(static_cast<u32>(sender), static_cast<u32>(receiver), handler, calls);
        };
    }

    // The device as `from` should see it on a bus: itself in the same domain, or a stand-in that
    // waits for its domain to reach `from`'s time. `polled` lists registers, by address and size
    // in bytes, that software polls, which may answer from a recent read; see RemoteDevice.
    IoDevice& reach(const void* from, IoDevice& device,
                    std::initializer_list<std::pair<u32, unsigned>> polled = {});

    // Messages from `from`'s domain reach `to`'s after `latency`, rather than the lookahead. See
    // How far the leading domain may run past where it's safe to stop: see
    // Clock::set_leader_pass(). In one domain, where nothing can depend on the host, it does
    // nothing.
    void let_leader_pass(Tick pass) {
        if (machine_.clock_) {
            machine_.clock_->set_leader_pass(pass);
        }
    }

    // Clock::set_latency(). Between two devices of one domain, as in a machine of one domain or
    // the reference's, where only the IOP stands apart, it does nothing: nothing is sent.
    void set_latency(const void* from, const void* to, Tick latency) {
        if (!machine_.clock_ || domain_of(from) == domain_of(to)) {
            return;
        }
        machine_.clock_->set_latency(*machine_.schedulers_[domain_of(from)],
                                     *machine_.schedulers_[domain_of(to)], latency);
    }

    // A way for `from`, in the leading domain, to run an action with `to`'s domain standing at
    // `from`'s time, as for reading a device there. In one domain, it just runs the action.
    std::function<void(const std::function<void()>&)> synchronizer(const void* from,
                                                                   const void* to);

    // For the realtime machine's overlap (docs/overlap.md): a way to say that `follower`'s
    // domain is quiet towards the leader by rule (Clock::set_quiet_by_rule()), with how many
    // times it has sent the leader anything, and how many of those came late for the rule.
    // Empty in one domain.
    struct RuleQuiet {
        std::function<void(bool)> set;
        std::function<u64()> sent;
        std::function<u64()> late;
    };
    RuleQuiet quieter_by_rule(const void* follower);

private:
    // The parameter types of a lambda's call operator.
    template <class Function> struct parameters_of;
    template <class Object, class Result, class... Parameters>
    struct parameters_of<Result (Object::*)(Parameters...) const> {
        using type = std::tuple<std::decay_t<Parameters>...>;
    };
    template <class Action>
    using argument_types = typename parameters_of<decltype(&Action::operator())>::type;

    template <class Action, class... Parameters>
    auto link_with(const void* from, const void* to, Action action, std::tuple<Parameters...>) {
        static_assert(sizeof...(Parameters) <= 4, "a link carries at most four arguments");
        static_assert(((std::is_integral_v<Parameters> && sizeof(Parameters) <= 4) && ...),
                      "a link's arguments must be integers or flags");

        const std::size_t sender = domain_of(from);
        const std::size_t receiver = domain_of(to);
        Clock* clock = machine_.clock_.get();

        u32 handler = 0;
        if (sender != receiver) {
            add_route(sender, receiver);
            handler = clock->add_handler([action](const Clock::Arguments& arguments) {
                [&]<std::size_t... I>(std::index_sequence<I...>) {
                    action(static_cast<Parameters>(arguments[I])...);
                }(std::index_sequence_for<Parameters...>{});
            });
        }

        return [=](Parameters... arguments) {
            if (sender == receiver) {
                action(arguments...);
            } else {
                clock->post(static_cast<u32>(sender), static_cast<u32>(receiver), handler,
                            Clock::Arguments{static_cast<u32>(arguments)...});
            }
        };
    }

public:
    // Every route between domains that nothing was built to use carries nothing, so the receiver
    // needn't wait for the sender at all.
    Machine build();

    // A way for a device in follower `follower` to say whether it is quiet towards the leader: see
    // Clock::set_quiet(), whose rules for when it may change apply. In one domain, or for a device
    // in the leading one, it does nothing.
    std::function<void(bool)> quieter(const void* follower);
    // The same for Clock::quiet_but_for(): `follower` sends the leader nothing but for what
    // `cause` sends it. Nothing, where the two aren't followers in domains of their own.
    std::function<void(bool)> quieter_but_for(const void* follower, const void* cause,
                                              const std::atomic<Tick>& last_cause,
                                              const std::atomic<Tick>& settled_after);

private:
    struct Place {
        const char* start;
        std::size_t size;
        std::size_t domain;
    };

    std::size_t domain_of(const void* part) const;

    template <class T>
    Channel<T>* make_channel(std::size_t domain, const std::string& name, std::size_t capacity) {
        auto channel = std::make_shared<Channel<T>>(*machine_.schedulers_[domain], name, capacity);
        Channel<T>* pointer = channel.get();
        machine_.channels_.push_back(std::move(channel));
        return pointer;
    }

    // A connection's part of a state. Any layout keeps the items as the reader sees them: a
    // channel between domains is two, the writer's holding what it sent until it hears that the
    // reader took it, which in one domain is one channel. Only the same layout keeps both exactly.
    template <class T>
    void add_channel_state(Channel<T>* writer, Channel<T>* reader, const std::string& name,
                           std::size_t own_capacity) {
        Machine::Serializer serializer;
        serializer.portable = [writer, reader, section = "channel " + name](StateArchive& archive) {
            archive.section(section);
            std::vector<typename Channel<T>::SavedItem> items;
            if (!archive.loading()) {
                items = reader->saved_items();
            }
            archive(items);
            if (archive.loading()) {
                reader->load_items(items, writer != reader);
                if (writer != reader) {
                    writer->load_items(items, false);
                }
            }
        };
        if (writer != reader) {
            serializer.native = [writer, reader](StateArchive& archive) {
                writer->serialize(archive);
                reader->serialize(archive);
            };
            machine_.channels_fit_.push_back(
                [reader, own_capacity] { return reader->size() <= own_capacity; });
        }
        machine_.serializers_.push_back(std::move(serializer));
    }

    Machine machine_;
    std::size_t current_ = 0;
    std::vector<std::pair<std::size_t, std::size_t>> routes_; // Sender and receiver, by domain

    void add_route(std::size_t sender, std::size_t receiver) {
        routes_.emplace_back(sender, receiver);
    }
    std::vector<Place> places_;
};
